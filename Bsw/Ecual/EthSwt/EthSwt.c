/*
 * EthSwt.c - Ethernet Switch Driver: switch MEM 4 cong chay trong MCU. Bai 17: docs/lesson17-ethswt.html
 *
 * "Phan cung switch" duoc viet bang C:
 *   EthSwt_Ingress   : 1 frame vao cong N -> kiem tra cong/VLAN -> hoc MAC nguon -> quyet dinh cong ra
 *                      (EthSwt_Lsn_ForwardMask: ARL hoac flood) -> mirror -> giao ra tung cong
 *   EthSwt_Deliver   : P1 = Eth_Stm32_TransmitSrc (giu MAC nguon cua ECU ao), P0 = them tail tag roi
 *                      EthIf_Lsn_HostRxIndication, P2/P3 = endpoint cua bai hoc
 *   Hang doi noi bo  : khong goi nguoc vao lwIP khi dang o trong lwIP (host gui -> ECU ao tra loi ngay
 *                      -> phai doi toi EthSwt_MainFunction moi giao cho host). Tuong tu cho endpoint.
 *   EthSwt_MainFunction : giao hang doi, lao hoa ARL moi 1 s.
 *
 * Trong ECU that, phan tren nam trong chip switch. Driver EthSwt chi cau hinh chip (qua SPI/MDIO)
 * va doc trang thai (link, ARL, bo dem); xem docs muc 6.
 */
#include "EthSwt.h"
#include "Eth.h"
#include "EthTrcv.h"
#include "EthIf.h"
#include "stm32f4xx_hal.h"   /* HAL_GetTick */
#include <string.h>

#define ARL_VALID    0x01U
#define ARL_STATIC   0x02U
#define ARL_STORED   0x04U   /* tao boi EthSwt_StoreConfiguration */

#define ETHSWT_MAX_TX_MGMT  8U   /* so BufIdx Eth co the gan management info (>= ETH_TX_BUF_TOTAL) */

#define BIT(p)  ((uint8)(1U << (p)))

typedef struct
{
  uint8  mac[6];
  uint16 vid;
  uint8  port;
  uint8  flags;
  uint32 lastSeen;      /* HAL_GetTick() lan cuoi thay MAC nay lam MAC nguon */
} EthSwt_ArlType;

typedef struct
{
  uint16 vid;
  uint8  members;       /* mat na cong thanh vien */
  uint8  used;
} EthSwt_VlanType;

typedef struct
{
  uint16 len;           /* do dai frame (khong tail tag) */
  uint8  target;        /* cong se giao */
  uint8  inPort;        /* cong vao (de ghi tail tag) */
  uint8  isMirror;
  uint8  pad[3];
  uint8  data[ETHSWT_FRAME_MAX_LEN];
} EthSwt_QSlotType;

/* Frame tach doi: header 14 byte va payload co the nam o 2 buffer khac nhau */
typedef struct
{
  const uint8 *hdr;     /* dich(6) | nguon(6) | EtherType(2) */
  const uint8 *pay;
  uint16       payLen;
} EthSwt_FrameRefType;

static const EthSwt_ConfigType *s_cfg = NULL_PTR;
static boolean s_init = FALSE;
static uint8   s_hostPort = ETHSWT_PORT_NONE, s_upPort = ETHSWT_PORT_NONE;
static uint8   s_hostMac[6];
static Eth_ModeType s_mode[ETHSWT_NUM_PORTS];
static uint8   s_learn[ETHSWT_NUM_PORTS];
static EthSwt_ArlType  s_arl[ETHSWT_ARL_SIZE];
static EthSwt_VlanType s_vlan[ETHSWT_MAX_VLANS];
static uint16  s_agingS = ETHSWT_ARL_AGING_DEFAULT_S;
static uint32  s_tAge = 0U;

static EthSwt_PortMirrorCfgType s_mirCfg;
static boolean s_mirCfgValid = FALSE, s_mirOn = FALSE;
static uint32  s_mirCnt = 0U;

static EthSwt_Lsn_PortRxFnType s_rxFn[ETHSWT_NUM_PORTS];
static EthSwt_Lsn_FrameHookType s_frameHook = NULL_PTR;

static uint8   s_txMgmt[ETHSWT_MAX_TX_MGMT];          /* mat na cong ra cho buffer Tx cua host */

static EthSwt_QSlotType s_q[ETHSWT_QUEUE_LEN] __attribute__((aligned(4)));
static uint8   s_qHead = 0U, s_qCount = 0U;
static uint8   s_hostDepth = 0U;    /* > 0: dang o trong duong host (lwIP) -> giao host phai xep hang */
static uint8   s_epDepth = 0U;      /* > 0: dang o trong endpoint cong ao */
static uint8   s_hostBuf[ETHSWT_FRAME_MAX_LEN] __attribute__((aligned(4)));
static uint8   s_epBuf[ETHSWT_FRAME_MAX_LEN] __attribute__((aligned(4)));

static EthSwt_Lsn_DiagType s_diag;

static const uint8 s_bcast[6] = { 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU };

static void EthSwt_DetError(void)
{
  s_diag.detErrors++;
}

#define ETHSWT_CHECK(sw)        ((s_init == TRUE) && ((sw) < ETHSWT_MAX_SWITCHES))
#define ETHSWT_CHECK_PORT(sw, p) (ETHSWT_CHECK(sw) && ((p) < s_cfg->NumPorts))

static boolean EthSwt_IsGroup(const uint8 *mac)
{
  return ((mac[0] & 0x01U) != 0U) ? TRUE : FALSE;   /* bit I/G: broadcast hoac multicast */
}

/* ------------------------------------------------------------------ */
/* VLAN                                                                 */
/* ------------------------------------------------------------------ */

static uint8 EthSwt_VlanMembers(uint16 vid)
{
  uint8 i;
  for (i = 0U; i < ETHSWT_MAX_VLANS; i++)
  {
    if ((s_vlan[i].used != 0U) && (s_vlan[i].vid == vid))
    {
      return s_vlan[i].members;
    }
  }
  return 0U;
}

static Std_ReturnType EthSwt_VlanSet(uint8 port, uint16 vid, boolean enable)
{
  uint8 i, freeIdx = 0xFFU;

  for (i = 0U; i < ETHSWT_MAX_VLANS; i++)
  {
    if ((s_vlan[i].used != 0U) && (s_vlan[i].vid == vid))
    {
      if (enable == TRUE) { s_vlan[i].members |= BIT(port); }
      else
      {
        s_vlan[i].members &= (uint8)~BIT(port);
        if (s_vlan[i].members == 0U) { s_vlan[i].used = 0U; }
      }
      return E_OK;
    }
    if ((s_vlan[i].used == 0U) && (freeIdx == 0xFFU)) { freeIdx = i; }
  }
  if (enable != TRUE)
  {
    return E_OK;                                      /* khong phai thanh vien: khong co gi de bo */
  }
  if (freeIdx == 0xFFU)
  {
    return E_NOT_OK;                                  /* bang VLAN day */
  }
  s_vlan[freeIdx].vid = vid;
  s_vlan[freeIdx].members = BIT(port);
  s_vlan[freeIdx].used = 1U;
  return E_OK;
}

/* VID cua frame: tag 802.1Q neu co (VID 0 = chi co uu tien -> PVID), khong thi PVID cua cong vao */
static uint16 EthSwt_FrameVid(uint8 inPort, const EthSwt_FrameRefType *f)
{
  uint16 type = (uint16)(((uint16)f->hdr[12] << 8) | f->hdr[13]);
  if ((type == 0x8100U) && (f->payLen >= 2U))
  {
    uint16 vid = (uint16)((((uint16)f->pay[0] << 8) | f->pay[1]) & 0x0FFFU);
    if (vid != 0U)
    {
      return vid;
    }
  }
  return s_cfg->Port[inPort].Pvid;
}

boolean EthSwt_Lsn_PortCanForward(uint8 PortIdx, uint16 Vid)
{
  if ((s_init != TRUE) || (PortIdx >= s_cfg->NumPorts))
  {
    return FALSE;
  }
  return ((s_mode[PortIdx] == ETH_MODE_ACTIVE) && ((EthSwt_VlanMembers(Vid) & BIT(PortIdx)) != 0U)) ? TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* ARL (Address Resolution Logic)                                      */
/* ------------------------------------------------------------------ */

static sint16 EthSwt_ArlFind(const uint8 *mac, uint16 vid)
{
  uint8 i;
  for (i = 0U; i < ETHSWT_ARL_SIZE; i++)
  {
    if (((s_arl[i].flags & ARL_VALID) != 0U) && (s_arl[i].vid == vid) && (memcmp(s_arl[i].mac, mac, 6U) == 0))
    {
      return (sint16)i;
    }
  }
  return -1;
}

boolean EthSwt_Lsn_ArlLookup(const uint8 *MacAddrPtr, uint16 Vid, uint8 *PortPtr)
{
  sint16 i;
  if ((s_init != TRUE) || (MacAddrPtr == NULL_PTR) || (PortPtr == NULL_PTR))
  {
    return FALSE;
  }
  i = EthSwt_ArlFind(MacAddrPtr, Vid);
  if (i < 0)
  {
    return FALSE;
  }
  *PortPtr = s_arl[i].port;
  return TRUE;
}

static sint16 EthSwt_ArlAlloc(void)
{
  uint8 i;
  for (i = 0U; i < ETHSWT_ARL_SIZE; i++)
  {
    if ((s_arl[i].flags & ARL_VALID) == 0U)
    {
      return (sint16)i;
    }
  }
  return -1;
}

/* Hoc: MAC nguon src (unicast) vua vao tu cong port trong VLAN vid */
static void EthSwt_Learn(const uint8 *src, uint16 vid, uint8 port)
{
  sint16 i = EthSwt_ArlFind(src, vid);
  uint32 now = HAL_GetTick();

  if (i >= 0)
  {
    if ((s_arl[i].flags & ARL_STATIC) != 0U)
    {
      return;                                         /* dong tinh: khong doi cong, khong lao hoa */
    }
    if (s_arl[i].port != port)
    {
      s_arl[i].port = port;                           /* station move: may tram doi cong */
      s_diag.moved++;
    }
    s_arl[i].lastSeen = now;
    return;
  }
  i = EthSwt_ArlAlloc();
  if (i < 0)
  {
    s_diag.arlFull++;                                 /* bang day: frame toi MAC nay se bi flood */
    return;
  }
  memcpy(s_arl[i].mac, src, 6U);
  s_arl[i].vid = vid;
  s_arl[i].port = port;
  s_arl[i].flags = ARL_VALID;
  s_arl[i].lastSeen = now;
  s_diag.learned++;
}

static void EthSwt_ArlFlushPort(uint8 port)
{
  uint8 i;
  for (i = 0U; i < ETHSWT_ARL_SIZE; i++)
  {
    if (((s_arl[i].flags & (ARL_VALID | ARL_STATIC)) == ARL_VALID) && (s_arl[i].port == port))
    {
      s_arl[i].flags = 0U;
    }
  }
}

static void EthSwt_ArlAge(void)
{
  uint8 i;
  uint32 now = HAL_GetTick();

  if (s_agingS == 0U)
  {
    return;
  }
  for (i = 0U; i < ETHSWT_ARL_SIZE; i++)
  {
    if (((s_arl[i].flags & (ARL_VALID | ARL_STATIC)) == ARL_VALID) &&
        ((now - s_arl[i].lastSeen) >= ((uint32)s_agingS * 1000U)))
    {
      s_arl[i].flags = 0U;
      s_diag.agedOut++;
    }
  }
}

/* ------------------------------------------------------------------ */
/* Quyet dinh chuyen frame (ham thuan, bai tap 17.6 viet lai)           */
/* ------------------------------------------------------------------ */

uint8 EthSwt_Lsn_ForwardMask(uint8 InPort, const uint8 *DstMac, uint16 Vid)
{
  uint8 p, outPort, mask = 0U;

  if ((s_init != TRUE) || (DstMac == NULL_PTR) || (EthSwt_Lsn_PortCanForward(InPort, Vid) != TRUE))
  {
    return 0U;                                        /* cong vao tat / khong thuoc VLAN: bo */
  }
  if ((EthSwt_IsGroup(DstMac) != TRUE) && (EthSwt_Lsn_ArlLookup(DstMac, Vid, &outPort) == TRUE))
  {
    if (outPort == InPort)
    {
      return 0U;                                      /* dich o ngay cong vao: loc, khong gui nguoc */
    }
    return (EthSwt_Lsn_PortCanForward(outPort, Vid) == TRUE) ? BIT(outPort) : 0U;
  }
  /* Broadcast, multicast, unicast chua biet: flood toi moi cong khac cung VLAN dang bat */
  for (p = 0U; p < s_cfg->NumPorts; p++)
  {
    if ((p != InPort) && (EthSwt_Lsn_PortCanForward(p, Vid) == TRUE))
    {
      mask |= BIT(p);
    }
  }
  return mask;
}

/* ------------------------------------------------------------------ */
/* Giao frame ra cong                                                   */
/* ------------------------------------------------------------------ */

static uint16 EthSwt_CopyFrame(uint8 *dst, const EthSwt_FrameRefType *f)
{
  memcpy(dst, f->hdr, 14U);
  memcpy(&dst[14], f->pay, f->payLen);
  return (uint16)(14U + f->payLen);
}

static void EthSwt_Enqueue(uint8 target, uint8 inPort, boolean isMirror, const EthSwt_FrameRefType *f)
{
  EthSwt_QSlotType *q;

  if (s_qCount >= ETHSWT_QUEUE_LEN)
  {
    s_diag.queueFull++;
    s_diag.port[target].txDropped++;
    return;
  }
  q = &s_q[(s_qHead + s_qCount) % ETHSWT_QUEUE_LEN];
  q->len = EthSwt_CopyFrame(q->data, f);
  q->target = target;
  q->inPort = inPort;
  q->isMirror = (isMirror == TRUE) ? 1U : 0U;
  s_qCount++;
  s_diag.queued++;
  if (s_qCount > s_diag.queueHighWater) { s_diag.queueHighWater = s_qCount; }
}

/* buf chua frame (len byte, tu MAC dich) va con cho cho 1 byte tail tag */
static void EthSwt_HostDeliverBuf(uint8 *buf, uint16 len, Eth_BufIdxType bufIdx, uint8 inPort)
{
  Eth_FrameType type = (Eth_FrameType)(((uint16)buf[12] << 8) | buf[13]);
  boolean isBc = (memcmp(buf, s_bcast, 6U) == 0) ? TRUE : FALSE;

  buf[len] = inPort;                                  /* tail tag: cong vao */
  s_hostDepth++;
  EthIf_Lsn_HostRxIndication(s_cfg->Port[s_hostPort].EthCtrlIdx, bufIdx, type, isBc,
                             &buf[6], &buf[14], (uint16)(len - 14U + ETHSWT_TAIL_TAG_LEN));
  s_hostDepth--;
  s_diag.port[s_hostPort].txFrames++;
}

/* Gui ra cong vat ly bang Eth controller, giu MAC nguon cua frame */
static void EthSwt_UplinkSend(uint8 port, const EthSwt_FrameRefType *f)
{
  uint8 ctrl = s_cfg->Port[port].EthCtrlIdx;
  Eth_BufIdxType idx = 0U;
  uint8 *p = NULL_PTR;
  uint16 l = f->payLen;
  BufReq_ReturnType r = Eth_ProvideTxBuffer(ctrl, 0U, &idx, &p, &l);

  if (r == BUFREQ_E_BUSY)
  {
    Eth_TxConfirmation(ctrl);                         /* giai phong buffer da gui xong, thu lai 1 lan */
    l = f->payLen;
    r = Eth_ProvideTxBuffer(ctrl, 0U, &idx, &p, &l);
  }
  if (r != BUFREQ_OK)
  {
    s_diag.port[port].txDropped++;
    return;
  }
  memcpy(p, f->pay, f->payLen);
  if (Eth_Stm32_TransmitSrc(ctrl, idx, (Eth_FrameType)(((uint16)f->hdr[12] << 8) | f->hdr[13]), FALSE,
                            f->payLen, &f->hdr[0], &f->hdr[6]) != E_OK)
  {
    (void)Eth_Transmit(ctrl, idx, 0U, FALSE, 0U, &f->hdr[0]);   /* tra buffer */
    s_diag.port[port].txDropped++;
    return;
  }
  s_diag.port[port].txFrames++;
}

static void EthSwt_EndpointDeliver(uint8 port, const uint8 *frame, uint16 len)
{
  s_epDepth++;
  s_rxFn[port](port, frame, len);
  s_epDepth--;
  s_diag.port[port].txFrames++;
}

static void EthSwt_Deliver(uint8 port, uint8 inPort, boolean isMirror, const EthSwt_FrameRefType *f)
{
  uint8 role = s_cfg->Port[port].Role;
  uint16 len = (uint16)(14U + f->payLen);

  if (isMirror == TRUE)
  {
    s_diag.port[port].txMirror++;
  }
  if ((len + ETHSWT_TAIL_TAG_LEN) > ETHSWT_FRAME_MAX_LEN)
  {
    s_diag.port[port].txDropped++;
    return;
  }

  if (role == (uint8)ETHSWT_LSN_PORT_PHY)
  {
    if (s_cfg->Port[inPort].Role == (uint8)ETHSWT_LSN_PORT_HOST)
    {
      return;                                         /* frame cua host: EthIf tu goi Eth_Transmit */
    }
    EthSwt_UplinkSend(port, f);
  }
  else if (role == (uint8)ETHSWT_LSN_PORT_HOST)
  {
    /* Mo phong bo loc MAC cua host: Eth controller dang mo (promiscuous) de nhan frame cho ECU ao,
     * nen switch tu bo unicast khong gui cho host (tru ban sao mirror) */
    if ((isMirror != TRUE) && (EthSwt_IsGroup(f->hdr) != TRUE) && (memcmp(f->hdr, s_hostMac, 6U) != 0))
    {
      s_diag.hostFiltered++;
      return;
    }
    if (s_hostDepth > 0U)
    {
      EthSwt_Enqueue(port, inPort, isMirror, f);      /* dang o trong lwIP: giao sau */
      return;
    }
    (void)EthSwt_CopyFrame(s_hostBuf, f);
    EthSwt_HostDeliverBuf(s_hostBuf, len, 0U, inPort);
  }
  else
  {
    if (s_rxFn[port] == NULL_PTR)
    {
      s_diag.port[port].txDropped++;                  /* cong ao chua gan endpoint */
      return;
    }
    if (s_epDepth > 0U)
    {
      EthSwt_Enqueue(port, inPort, isMirror, f);
      return;
    }
    if (f->pay == &f->hdr[14])
    {
      EthSwt_EndpointDeliver(port, f->hdr, len);      /* frame lien tuc: khong can chep */
    }
    else
    {
      (void)EthSwt_CopyFrame(s_epBuf, f);
      EthSwt_EndpointDeliver(port, s_epBuf, len);
    }
  }
}

/* Mot frame vao cong inPort. steerMask != 0: frame host co tail tag chi dinh cong ra (bo qua ARL).
 * Tra ve mat na cong da giao (gom ban sao mirror). */
static uint8 EthSwt_Ingress(uint8 inPort, const EthSwt_FrameRefType *f, uint8 steerMask)
{
  const uint8 *dst = &f->hdr[0];
  const uint8 *src = &f->hdr[6];
  uint16 vid = EthSwt_FrameVid(inPort, f);
  EthSwt_Lsn_PortCountersType *pc = &s_diag.port[inPort];
  uint8 mask, mir = 0U, p, outPort;

  if ((s_mode[inPort] != ETH_MODE_ACTIVE) ||
      ((steerMask == 0U) && ((EthSwt_VlanMembers(vid) & BIT(inPort)) == 0U)))
  {
    pc->rxDropped++;
    return 0U;
  }
  pc->rxFrames++;
  pc->rxBytes += (uint32)(14U + f->payLen);
  if (EthSwt_IsGroup(dst) == TRUE) { pc->rxBcMc++; }

  /* 1. Hoc MAC nguon */
  if ((s_learn[inPort] != (uint8)ETHSWT_MACLEARNING_HWDISABLED) && (EthSwt_IsGroup(src) != TRUE))
  {
    EthSwt_Learn(src, vid, inPort);
  }

  /* 2. Quyet dinh cong ra */
  if (steerMask != 0U)
  {
    mask = 0U;
    for (p = 0U; p < s_cfg->NumPorts; p++)
    {
      if ((p != inPort) && ((steerMask & BIT(p)) != 0U) && (s_mode[p] == ETH_MODE_ACTIVE))
      {
        mask |= BIT(p);
      }
    }
    s_diag.steered++;
  }
  else
  {
    mask = EthSwt_Lsn_ForwardMask(inPort, dst, vid);
    if (EthSwt_IsGroup(dst) == TRUE)                                   { s_diag.bcMcFlood++; }
    else if (EthSwt_Lsn_ArlLookup(dst, vid, &outPort) != TRUE)         { s_diag.unknownUnicast++; }
    else if (outPort == inPort)                                        { s_diag.filteredSamePort++; }
    else                                                               { s_diag.knownUnicast++; }
    if (s_frameHook != NULL_PTR)
    {
      s_frameHook(inPort, dst, src, vid, mask);
    }
  }

  /* 3. Port mirroring: sao chep toi capture port neu frame vao/ra cong duoc theo doi */
  if (s_mirOn == TRUE)
  {
    uint8 cap = s_mirCfg.CapturePortIdx;
    if ((((s_mirCfg.TrafficDirectionIngressBitMask & BIT(inPort)) != 0U) ||
         ((s_mirCfg.TrafficDirectionEgressBitMask & mask) != 0U)) &&
        (cap != inPort) && ((mask & BIT(cap)) == 0U) && (s_mode[cap] == ETH_MODE_ACTIVE))
    {
      uint16 div = (s_mirCfg.MirroringPacketDivider == 0U) ? 1U : s_mirCfg.MirroringPacketDivider;
      s_mirCnt++;
      if ((s_mirCnt % div) == 0U)
      {
        mir = BIT(cap);
        s_diag.mirrored++;
      }
    }
  }

  /* 4. Giao */
  for (p = 0U; p < s_cfg->NumPorts; p++)
  {
    if ((mask & BIT(p)) != 0U)
    {
      EthSwt_Deliver(p, inPort, FALSE, f);
    }
    else if ((mir & BIT(p)) != 0U)
    {
      EthSwt_Deliver(p, inPort, TRUE, f);
    }
    else
    {
      /* khong giao */
    }
  }
  return (uint8)(mask | mir);
}

/* ------------------------------------------------------------------ */
/* Hook cho EthIf                                                       */
/* ------------------------------------------------------------------ */

static boolean EthSwt_UplinkRx(uint8 EthCtrlIdx, Eth_FrameType FrameType, boolean IsBroadcast,
                               const uint8 *PhysAddrPtr, const Eth_DataType *DataPtr, uint16 LenByte)
{
  EthSwt_FrameRefType f;
  (void)FrameType;
  (void)IsBroadcast;

  if ((s_init != TRUE) || (s_upPort == ETHSWT_PORT_NONE) || (s_cfg->Port[s_upPort].EthCtrlIdx != EthCtrlIdx))
  {
    return FALSE;                                     /* khong phai cong cua switch: EthIf xu ly nhu cu */
  }
  f.hdr = &PhysAddrPtr[-6];                           /* Eth.c: buffer frame lien tuc, MAC dich dung truoc */
  f.pay = DataPtr;
  f.payLen = LenByte;
  (void)EthSwt_Ingress(s_upPort, &f, 0U);
  return TRUE;
}

static boolean EthSwt_HostTx(uint8 EthCtrlIdx, Eth_BufIdxType BufIdx, Eth_FrameType FrameType,
                             const uint8 *DstMacPtr, const uint8 *DataPtr, uint16 *LenBytePtr)
{
  uint8 hdr[14];
  uint8 steer = 0U, mask;
  EthSwt_FrameRefType f;
  (void)EthCtrlIdx;
  (void)BufIdx;

  if ((s_init != TRUE) || (s_hostPort == ETHSWT_PORT_NONE) || (LenBytePtr == NULL_PTR))
  {
    return TRUE;
  }
  /* "Chip switch" doc va bo tail tag o cuoi frame tu host */
  if (*LenBytePtr >= ETHSWT_TAIL_TAG_LEN)
  {
    steer = DataPtr[*LenBytePtr - 1U];
    *LenBytePtr = (uint16)(*LenBytePtr - ETHSWT_TAIL_TAG_LEN);
  }
  s_diag.lastTxTailTag = steer;

  memcpy(&hdr[0], DstMacPtr, 6U);
  memcpy(&hdr[6], s_hostMac, 6U);
  hdr[12] = (uint8)(FrameType >> 8);
  hdr[13] = (uint8)(FrameType & 0xFFU);
  f.hdr = hdr;
  f.pay = DataPtr;
  f.payLen = *LenBytePtr;

  s_hostDepth++;
  mask = EthSwt_Ingress(s_hostPort, &f, steer);
  s_hostDepth--;

  if ((s_upPort != ETHSWT_PORT_NONE) && ((mask & BIT(s_upPort)) != 0U))
  {
    s_diag.port[s_upPort].txFrames++;                 /* EthIf se goi Eth_Transmit */
    return TRUE;
  }
  return FALSE;
}

static const EthIf_Lsn_SwitchHooksType s_hooks =
{
  .UplinkRx             = EthSwt_UplinkRx,
  .RxProcessFrame       = EthSwt_EthRxProcessFrame,
  .RxFinishedIndication = EthSwt_EthRxFinishedIndication,
  .TxAdaptBufferLength  = EthSwt_EthTxAdaptBufferLength,
  .TxProcessFrame       = EthSwt_EthTxProcessFrame,
  .HostTx               = EthSwt_HostTx,
  .TxFinishedIndication = EthSwt_EthTxFinishedIndication,
};

const EthIf_Lsn_SwitchHooksType *EthSwt_Lsn_GetEthIfHooks(void)
{
  return &s_hooks;
}

/* ------------------------------------------------------------------ */
/* API chuan                                                            */
/* ------------------------------------------------------------------ */

void EthSwt_Init(const EthSwt_ConfigType *CfgPtr)
{
  uint8 p;

  if ((CfgPtr == NULL_PTR) || (CfgPtr->Port == NULL_PTR) || (CfgPtr->NumPorts == 0U) ||
      (CfgPtr->NumPorts > ETHSWT_NUM_PORTS))
  {
    EthSwt_DetError();
    return;
  }
  s_init = FALSE;
  s_cfg = CfgPtr;
  memset(s_arl, 0, sizeof(s_arl));
  memset(s_vlan, 0, sizeof(s_vlan));
  memset(s_rxFn, 0, sizeof(s_rxFn));
  memset(s_txMgmt, 0, sizeof(s_txMgmt));
  memset(&s_diag, 0, sizeof(s_diag));
  memset(&s_mirCfg, 0, sizeof(s_mirCfg));
  s_mirCfgValid = FALSE;
  s_mirOn = FALSE;
  s_mirCnt = 0U;
  s_qHead = s_qCount = 0U;
  s_hostDepth = s_epDepth = 0U;
  s_frameHook = NULL_PTR;
  s_hostPort = s_upPort = ETHSWT_PORT_NONE;
  s_agingS = CfgPtr->ArlAgingTimeS;

  for (p = 0U; p < CfgPtr->NumPorts; p++)
  {
    const EthSwt_PortConfigType *pc = &CfgPtr->Port[p];
    s_mode[p] = ETH_MODE_DOWN;                        /* cong bat bang EthSwt_SetSwitchPortMode */
    s_learn[p] = pc->MacLearning;
    (void)EthSwt_VlanSet(p, pc->Pvid, TRUE);          /* moi cong thuoc VLAN mac dinh cua no */
    if ((pc->Role == (uint8)ETHSWT_LSN_PORT_HOST) && (s_hostPort == ETHSWT_PORT_NONE)) { s_hostPort = p; }
    if ((pc->Role == (uint8)ETHSWT_LSN_PORT_PHY) && (s_upPort == ETHSWT_PORT_NONE))    { s_upPort = p; }
  }
  memset(s_hostMac, 0, sizeof(s_hostMac));
  if (s_hostPort != ETHSWT_PORT_NONE)
  {
    Eth_GetPhysAddr(CfgPtr->Port[s_hostPort].EthCtrlIdx, s_hostMac);
  }
  s_tAge = HAL_GetTick();
  s_init = TRUE;

  if ((CfgPtr->HostMacStatic == TRUE) && (s_hostPort != ETHSWT_PORT_NONE))
  {
    (void)EthSwt_Lsn_AddStaticEntry(s_hostMac, CfgPtr->Port[s_hostPort].Pvid, s_hostPort);
  }
  for (p = 0U; (CfgPtr->StaticArl != NULL_PTR) && (p < CfgPtr->NumStaticArl); p++)
  {
    (void)EthSwt_Lsn_AddStaticEntry(CfgPtr->StaticArl[p].MacAddr, CfgPtr->StaticArl[p].VlanId,
                                    CfgPtr->StaticArl[p].SwitchPort);
  }
  if ((CfgPtr->UplinkPromiscuous == TRUE) && (s_upPort != ETHSWT_PORT_NONE))
  {
    /* SWS Eth: them broadcast vao bo loc = mo hoan toan. Can de nhan frame gui toi MAC cua ECU ao. */
    (void)Eth_UpdatePhysAddrFilter(CfgPtr->Port[s_upPort].EthCtrlIdx, s_bcast, ETH_ADD_TO_FILTER);
  }
}

Std_ReturnType EthSwt_SetSwitchPortMode(uint8 SwitchIdx, uint8 SwitchPortIdx, Eth_ModeType PortMode)
{
  if (!ETHSWT_CHECK_PORT(SwitchIdx, SwitchPortIdx) || ((PortMode != ETH_MODE_DOWN) && (PortMode != ETH_MODE_ACTIVE)))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  if ((PortMode == ETH_MODE_DOWN) && (s_mode[SwitchPortIdx] == ETH_MODE_ACTIVE))
  {
    EthSwt_ArlFlushPort(SwitchPortIdx);               /* nhu switch that khi link cong rot */
  }
  /* Switch IC that: cong co PHY rieng se dua PHY xuong qua EthTrcv. O day PHY cua P1 cung la PHY
   * cua EthIfCtrl 0 (do EthIf quan ly), nen chi chan cong ve mat logic. */
  s_mode[SwitchPortIdx] = PortMode;
  return E_OK;
}

Std_ReturnType EthSwt_GetSwitchPortMode(uint8 SwitchIdx, uint8 SwitchPortIdx, Eth_ModeType *PortModePtr)
{
  if (!ETHSWT_CHECK_PORT(SwitchIdx, SwitchPortIdx) || (PortModePtr == NULL_PTR))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  *PortModePtr = s_mode[SwitchPortIdx];
  return E_OK;
}

Std_ReturnType EthSwt_GetLinkState(uint8 SwitchIdx, uint8 SwitchPortIdx, EthTrcv_LinkStateType *LinkStatePtr)
{
  const EthSwt_PortConfigType *pc;

  if (!ETHSWT_CHECK_PORT(SwitchIdx, SwitchPortIdx) || (LinkStatePtr == NULL_PTR))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  pc = &s_cfg->Port[SwitchPortIdx];
  *LinkStatePtr = ETHTRCV_LINK_STATE_DOWN;
  if (s_mode[SwitchPortIdx] != ETH_MODE_ACTIVE)
  {
    return E_OK;
  }
  if (pc->Role == (uint8)ETHSWT_LSN_PORT_PHY)
  {
    return (pc->TrcvIdx != ETHSWT_TRCV_NONE) ? EthTrcv_GetLinkState(pc->TrcvIdx, LinkStatePtr) : E_NOT_OK;
  }
  if ((pc->Role == (uint8)ETHSWT_LSN_PORT_HOST) || (s_rxFn[SwitchPortIdx] != NULL_PTR))
  {
    *LinkStatePtr = ETHTRCV_LINK_STATE_ACTIVE;        /* duong noi bo: luon "co link" khi cong bat */
  }
  return E_OK;
}

Std_ReturnType EthSwt_GetBaudRate(uint8 SwitchIdx, uint8 SwitchPortIdx, EthTrcv_BaudRateType *BaudRatePtr)
{
  const EthSwt_PortConfigType *pc;

  if (!ETHSWT_CHECK_PORT(SwitchIdx, SwitchPortIdx) || (BaudRatePtr == NULL_PTR))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  pc = &s_cfg->Port[SwitchPortIdx];
  if ((pc->Role == (uint8)ETHSWT_LSN_PORT_PHY) && (pc->TrcvIdx != ETHSWT_TRCV_NONE))
  {
    return EthTrcv_GetBaudRate(pc->TrcvIdx, BaudRatePtr);
  }
  *BaudRatePtr = ETHTRCV_BAUD_RATE_100MBIT;           /* cong noi bo: gia tri danh nghia */
  return E_OK;
}

Std_ReturnType EthSwt_GetDuplexMode(uint8 SwitchIdx, uint8 SwitchPortIdx, EthTrcv_DuplexModeType *DuplexModePtr)
{
  const EthSwt_PortConfigType *pc;

  if (!ETHSWT_CHECK_PORT(SwitchIdx, SwitchPortIdx) || (DuplexModePtr == NULL_PTR))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  pc = &s_cfg->Port[SwitchPortIdx];
  if ((pc->Role == (uint8)ETHSWT_LSN_PORT_PHY) && (pc->TrcvIdx != ETHSWT_TRCV_NONE))
  {
    return EthTrcv_GetDuplexMode(pc->TrcvIdx, DuplexModePtr);
  }
  *DuplexModePtr = ETHTRCV_DUPLEX_MODE_FULL;
  return E_OK;
}

Std_ReturnType EthSwt_GetPortMacAddr(const uint8 *MacAddrPtr, uint8 *SwitchIdxPtr, uint8 *PortIdxPtr)
{
  uint8 i;

  if ((s_init != TRUE) || (MacAddrPtr == NULL_PTR) || (SwitchIdxPtr == NULL_PTR) || (PortIdxPtr == NULL_PTR))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  for (i = 0U; i < ETHSWT_ARL_SIZE; i++)
  {
    if (((s_arl[i].flags & ARL_VALID) != 0U) && (memcmp(s_arl[i].mac, MacAddrPtr, 6U) == 0))
    {
      *SwitchIdxPtr = EthSwtConf_EthSwtConfig_Switch0;
      *PortIdxPtr = s_arl[i].port;
      return E_OK;
    }
  }
  return E_NOT_OK;
}

Std_ReturnType EthSwt_GetArlTable(uint8 SwitchIdx, uint32 *LenPtr, EthSwt_MacVlanType *ArlTableListPtr)
{
  uint8 i;
  uint32 n = 0U;

  if (!ETHSWT_CHECK(SwitchIdx) || (LenPtr == NULL_PTR) || (ArlTableListPtr == NULL_PTR))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  for (i = 0U; (i < ETHSWT_ARL_SIZE) && (n < *LenPtr); i++)
  {
    if ((s_arl[i].flags & ARL_VALID) != 0U)
    {
      memcpy(ArlTableListPtr[n].MacAddr, s_arl[i].mac, 6U);
      ArlTableListPtr[n].VlanId = s_arl[i].vid;
      ArlTableListPtr[n].SwitchPort = s_arl[i].port;
      n++;
    }
  }
  *LenPtr = n;
  return E_OK;
}

Std_ReturnType EthSwt_SetMacLearningMode(uint8 SwitchIdx, uint8 SwitchPortIdx, EthSwt_MacLearningType MacLearningMode)
{
  if (!ETHSWT_CHECK_PORT(SwitchIdx, SwitchPortIdx) || ((uint8)MacLearningMode > (uint8)ETHSWT_MACLEARNING_SWENABLED))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  s_learn[SwitchPortIdx] = (uint8)MacLearningMode;
  return E_OK;
}

Std_ReturnType EthSwt_EnableVlan(uint8 SwitchIdx, uint8 SwitchPortIdx, uint16 VlanId, boolean Enable)
{
  if (!ETHSWT_CHECK_PORT(SwitchIdx, SwitchPortIdx) || (VlanId == 0U) || (VlanId > 4094U))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  return EthSwt_VlanSet(SwitchPortIdx, VlanId, Enable);
}

Std_ReturnType EthSwt_StoreConfiguration(uint8 SwitchIdx)
{
  uint8 i;

  if (!ETHSWT_CHECK(SwitchIdx))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  /* SWS: luu bang MAC da hoc vao NV de lan khoi dong sau dung lai. Switch mem: bien thanh dong tinh. */
  for (i = 0U; i < ETHSWT_ARL_SIZE; i++)
  {
    if ((s_arl[i].flags & (ARL_VALID | ARL_STATIC)) == ARL_VALID)
    {
      s_arl[i].flags = (uint8)(ARL_VALID | ARL_STATIC | ARL_STORED);
    }
  }
  return E_OK;
}

Std_ReturnType EthSwt_ResetConfiguration(uint8 SwitchIdx)
{
  uint8 i;

  if (!ETHSWT_CHECK(SwitchIdx))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  for (i = 0U; i < ETHSWT_ARL_SIZE; i++)
  {
    if ((s_arl[i].flags & ARL_STORED) != 0U)
    {
      s_arl[i].flags = 0U;
    }
  }
  return E_OK;
}

Std_ReturnType EthSwt_WritePortMirrorConfiguration(uint8 MirroredSwitchIdx,
                                                   const EthSwt_PortMirrorCfgType *PortMirrorConfigurationPtr)
{
  if (!ETHSWT_CHECK(MirroredSwitchIdx) || (PortMirrorConfigurationPtr == NULL_PTR) ||
      (PortMirrorConfigurationPtr->CapturePortIdx >= s_cfg->NumPorts))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  s_mirCfg = *PortMirrorConfigurationPtr;
  s_mirCfg.TrafficDirectionIngressBitMask &= (uint8)~BIT(s_mirCfg.CapturePortIdx);  /* khong mirror chinh no */
  s_mirCfg.TrafficDirectionEgressBitMask  &= (uint8)~BIT(s_mirCfg.CapturePortIdx);
  s_mirCfgValid = TRUE;
  s_mirCnt = 0U;
  return E_OK;
}

Std_ReturnType EthSwt_ReadPortMirrorConfiguration(uint8 MirroredSwitchIdx,
                                                  EthSwt_PortMirrorCfgType *PortMirrorConfigurationPtr)
{
  if (!ETHSWT_CHECK(MirroredSwitchIdx) || (PortMirrorConfigurationPtr == NULL_PTR) || (s_mirCfgValid != TRUE))
  {
    return E_NOT_OK;
  }
  *PortMirrorConfigurationPtr = s_mirCfg;
  return E_OK;
}

Std_ReturnType EthSwt_DeletePortMirrorConfiguration(uint8 MirroredSwitchIdx)
{
  if (!ETHSWT_CHECK(MirroredSwitchIdx))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  s_mirOn = FALSE;
  s_mirCfgValid = FALSE;
  memset(&s_mirCfg, 0, sizeof(s_mirCfg));
  return E_OK;
}

Std_ReturnType EthSwt_SetPortMirrorState(uint8 MirroredSwitchIdx, EthSwt_PortMirrorStateType PortMirrorState)
{
  if (!ETHSWT_CHECK(MirroredSwitchIdx) ||
      ((PortMirrorState == PORT_MIRRORING_ENABLED) && (s_mirCfgValid != TRUE)))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  s_mirOn = (PortMirrorState == PORT_MIRRORING_ENABLED) ? TRUE : FALSE;
  return E_OK;
}

Std_ReturnType EthSwt_GetPortMirrorState(uint8 MirroredSwitchIdx, EthSwt_PortMirrorStateType *PortMirrorStatePtr)
{
  if (!ETHSWT_CHECK(MirroredSwitchIdx) || (PortMirrorStatePtr == NULL_PTR))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  *PortMirrorStatePtr = (s_mirOn == TRUE) ? PORT_MIRRORING_ENABLED : PORT_MIRRORING_DISABLED;
  return E_OK;
}

/* ---------------- Quan ly frame (tail tag) ---------------- */

Std_ReturnType EthSwt_SetMgmtInfo(uint8 CtrlIdx, Eth_BufIdxType BufIdx, const EthSwt_MgmtInfoType *MgmtInfoPtr)
{
  (void)CtrlIdx;
  if ((s_init != TRUE) || (MgmtInfoPtr == NULL_PTR) || (BufIdx >= ETHSWT_MAX_TX_MGMT) ||
      (MgmtInfoPtr->SwitchIdx >= ETHSWT_MAX_SWITCHES) || (MgmtInfoPtr->SwitchPortIdx >= s_cfg->NumPorts))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  s_txMgmt[BufIdx] |= BIT(MgmtInfoPtr->SwitchPortIdx);   /* goi nhieu lan = nhieu cong ra */
  return E_OK;
}

Std_ReturnType EthSwt_EthRxProcessFrame(uint8 CtrlIdx, Eth_BufIdxType BufIdx, const uint8 **DataPtr,
                                        uint16 *LengthPtr, boolean *IsMgmtFrameOnlyPtr)
{
  uint8 tag;
  (void)CtrlIdx;
  (void)BufIdx;

  if ((s_init != TRUE) || (DataPtr == NULL_PTR) || (*DataPtr == NULL_PTR) || (LengthPtr == NULL_PTR) ||
      (IsMgmtFrameOnlyPtr == NULL_PTR))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  if (*LengthPtr < ETHSWT_TAIL_TAG_LEN)
  {
    s_diag.rxTagErr++;
    return E_NOT_OK;
  }
  tag = (*DataPtr)[*LengthPtr - 1U];                  /* tail tag: byte cuoi = cong vao */
  if (tag >= s_cfg->NumPorts)
  {
    s_diag.rxTagErr++;
    return E_NOT_OK;
  }
  *LengthPtr = (uint16)(*LengthPtr - ETHSWT_TAIL_TAG_LEN);
  *IsMgmtFrameOnlyPtr = FALSE;                        /* frame binh thuong: EthIf phan phoi tiep */
  s_diag.lastRxTailTag = tag;
  s_diag.lastRxMgmtInfo.SwitchIdx = EthSwtConf_EthSwtConfig_Switch0;
  s_diag.lastRxMgmtInfo.SwitchPortIdx = tag;
  s_diag.hostRxFromPort[tag]++;
  return E_OK;
}

Std_ReturnType EthSwt_EthRxFinishedIndication(uint8 CtrlIdx, Eth_BufIdxType BufIdx)
{
  (void)CtrlIdx;
  (void)BufIdx;
  return (s_init == TRUE) ? E_OK : E_NOT_OK;          /* switch mem: khong co buffer rieng phai tra */
}

Std_ReturnType EthSwt_EthTxAdaptBufferLength(uint16 *LengthPtr)
{
  if ((s_init != TRUE) || (LengthPtr == NULL_PTR))
  {
    return E_NOT_OK;
  }
  *LengthPtr = (uint16)(*LengthPtr + ETHSWT_TAIL_TAG_LEN);   /* cho cho tail tag */
  return E_OK;
}

Std_ReturnType EthSwt_EthTxProcessFrame(uint8 CtrlIdx, Eth_BufIdxType BufIdx, uint8 **DataPtr, uint16 *LengthPtr)
{
  (void)CtrlIdx;
  if ((s_init != TRUE) || (DataPtr == NULL_PTR) || (*DataPtr == NULL_PTR) || (LengthPtr == NULL_PTR))
  {
    return E_NOT_OK;
  }
  /* Byte nay nam trong cho EthSwt_EthTxAdaptBufferLength da xin them */
  (*DataPtr)[*LengthPtr] = (BufIdx < ETHSWT_MAX_TX_MGMT) ? s_txMgmt[BufIdx] : 0U;
  *LengthPtr = (uint16)(*LengthPtr + ETHSWT_TAIL_TAG_LEN);
  return E_OK;
}

Std_ReturnType EthSwt_EthTxFinishedIndication(uint8 CtrlIdx, Eth_BufIdxType BufIdx)
{
  (void)CtrlIdx;
  if (BufIdx < ETHSWT_MAX_TX_MGMT)
  {
    s_txMgmt[BufIdx] = 0U;                            /* management info chi dung cho 1 frame */
  }
  return (s_init == TRUE) ? E_OK : E_NOT_OK;
}

void EthSwt_MainFunction(void)
{
  uint8 n = 0U;

  if (s_init != TRUE)
  {
    return;
  }
  /* 1. Giao frame da xep hang (host / cong ao) */
  while ((s_qCount > 0U) && (n < ETHSWT_QUEUE_PER_MAIN))
  {
    EthSwt_QSlotType *q = &s_q[s_qHead];
    uint8 t = q->target;

    if (s_mode[t] == ETH_MODE_ACTIVE)
    {
      if (s_cfg->Port[t].Role == (uint8)ETHSWT_LSN_PORT_HOST)
      {
        EthSwt_HostDeliverBuf(q->data, q->len, (Eth_BufIdxType)(1U + s_qHead), q->inPort);
      }
      else if (s_rxFn[t] != NULL_PTR)
      {
        EthSwt_EndpointDeliver(t, q->data, q->len);
      }
      else
      {
        s_diag.port[t].txDropped++;
      }
    }
    else
    {
      s_diag.port[t].txDropped++;                     /* cong da tat trong luc frame cho */
    }
    s_qHead = (uint8)((s_qHead + 1U) % ETHSWT_QUEUE_LEN);
    s_qCount--;
    n++;
  }
  /* 2. Lao hoa ARL moi 1 s */
  if ((HAL_GetTick() - s_tAge) >= 1000U)
  {
    s_tAge = HAL_GetTick();
    EthSwt_ArlAge();
  }
}

/* ------------------------------------------------------------------ */
/* Rieng cho bai hoc                                                    */
/* ------------------------------------------------------------------ */

Std_ReturnType EthSwt_Lsn_AttachPort(uint8 PortIdx, EthSwt_Lsn_PortRxFnType RxFn)
{
  if ((s_init != TRUE) || (PortIdx >= s_cfg->NumPorts) || (s_cfg->Port[PortIdx].Role != (uint8)ETHSWT_LSN_PORT_VIRTUAL))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  s_rxFn[PortIdx] = RxFn;
  return E_OK;
}

Std_ReturnType EthSwt_Lsn_PortTransmit(uint8 PortIdx, const uint8 *FramePtr, uint16 FrameLen)
{
  EthSwt_FrameRefType f;

  if ((s_init != TRUE) || (PortIdx >= s_cfg->NumPorts) || (FramePtr == NULL_PTR) || (FrameLen < 14U) ||
      ((FrameLen + ETHSWT_TAIL_TAG_LEN) > ETHSWT_FRAME_MAX_LEN) ||
      (s_cfg->Port[PortIdx].Role != (uint8)ETHSWT_LSN_PORT_VIRTUAL))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  f.hdr = FramePtr;
  f.pay = &FramePtr[14];
  f.payLen = (uint16)(FrameLen - 14U);
  (void)EthSwt_Ingress(PortIdx, &f, 0U);
  return E_OK;
}

Std_ReturnType EthSwt_Lsn_AddStaticEntry(const uint8 *MacAddrPtr, uint16 Vid, uint8 PortIdx)
{
  sint16 i;

  if ((s_init != TRUE) || (MacAddrPtr == NULL_PTR) || (PortIdx >= s_cfg->NumPorts) ||
      (EthSwt_IsGroup(MacAddrPtr) == TRUE))
  {
    EthSwt_DetError();
    return E_NOT_OK;
  }
  i = EthSwt_ArlFind(MacAddrPtr, Vid);
  if (i < 0)
  {
    i = EthSwt_ArlAlloc();
  }
  if (i < 0)
  {
    s_diag.arlFull++;
    return E_NOT_OK;
  }
  memcpy(s_arl[i].mac, MacAddrPtr, 6U);
  s_arl[i].vid = Vid;
  s_arl[i].port = PortIdx;
  s_arl[i].flags = (uint8)(ARL_VALID | ARL_STATIC);
  s_arl[i].lastSeen = HAL_GetTick();
  return E_OK;
}

void EthSwt_Lsn_ClearArl(boolean IncludeStatic)
{
  uint8 i;
  for (i = 0U; i < ETHSWT_ARL_SIZE; i++)
  {
    if ((IncludeStatic == TRUE) || ((s_arl[i].flags & ARL_STATIC) == 0U))
    {
      s_arl[i].flags = 0U;
    }
  }
}

void EthSwt_Lsn_SetAgingTime(uint16 Seconds)
{
  s_agingS = Seconds;
}

void EthSwt_Lsn_SetFrameHook(EthSwt_Lsn_FrameHookType Hook)
{
  s_frameHook = Hook;
}

boolean EthSwt_Lsn_GetArlEntry(uint8 Index, EthSwt_Lsn_ArlViewType *ViewPtr)
{
  if ((s_init != TRUE) || (Index >= ETHSWT_ARL_SIZE) || (ViewPtr == NULL_PTR) ||
      ((s_arl[Index].flags & ARL_VALID) == 0U))
  {
    return FALSE;
  }
  memcpy(ViewPtr->entry.MacAddr, s_arl[Index].mac, 6U);
  ViewPtr->entry.VlanId = s_arl[Index].vid;
  ViewPtr->entry.SwitchPort = s_arl[Index].port;
  ViewPtr->isStatic = ((s_arl[Index].flags & ARL_STATIC) != 0U) ? 1U : 0U;
  ViewPtr->ageS = (HAL_GetTick() - s_arl[Index].lastSeen) / 1000U;
  return TRUE;
}

const EthSwt_Lsn_DiagType *EthSwt_Lsn_GetDiag(void)
{
  uint8 i;
  uint32 used = 0U;

  for (i = 0U; i < ETHSWT_ARL_SIZE; i++)
  {
    if ((s_arl[i].flags & ARL_VALID) != 0U) { used++; }
  }
  s_diag.arlUsed = used;
  for (i = 0U; i < ETHSWT_NUM_PORTS; i++)
  {
    s_diag.portMode[i] = (s_mode[i] == ETH_MODE_ACTIVE) ? 1U : 0U;
    s_diag.learning[i] = s_learn[i];
  }
  s_diag.agingTimeS = s_agingS;
  s_diag.mirrorEnabled = (s_mirOn == TRUE) ? 1U : 0U;
  return &s_diag;
}

void EthSwt_Lsn_ResetCounters(void)
{
  uint32 hw = s_diag.queueHighWater;
  memset(&s_diag.port, 0, sizeof(s_diag.port));
  s_diag.learned = s_diag.moved = s_diag.agedOut = s_diag.arlFull = 0U;
  s_diag.knownUnicast = s_diag.unknownUnicast = s_diag.bcMcFlood = s_diag.filteredSamePort = 0U;
  s_diag.hostFiltered = s_diag.steered = s_diag.mirrored = 0U;
  s_diag.queued = s_diag.queueFull = 0U;
  s_diag.queueHighWater = hw;
  s_diag.rxTagErr = 0U;
  memset(s_diag.hostRxFromPort, 0, sizeof(s_diag.hostRxFromPort));
}
