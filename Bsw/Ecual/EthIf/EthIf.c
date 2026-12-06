/*
 * EthIf.c - Ethernet Interface (ECU Abstraction), ban day du cho bai 10.
 * Bai 10: docs/lesson10-ethif.html
 *
 * Luong nhan:  EthIf_MainFunctionRx -> Eth_Receive -> EthIf_RxIndication
 *              -> (VLAN? tim EthIfCtrl theo VID, go tag) -> tim owner theo EtherType
 *              -> <Owner>_RxIndication (vi du TcpIp_RxIndication)
 * Luong gui:   <User> -> EthIf_ProvideTxBuffer (ghi nho owner cua BufIdx, chen VLAN tag neu can)
 *              -> EthIf_Transmit -> Eth_Transmit
 *              EthIf_MainFunctionTx -> Eth_TxConfirmation -> EthIf_TxConfirmation -> <Owner>_TxConfirmation
 * Link:        EthIf_MainFunctionState -> EthTrcv_GetLinkState; link len -> GetBaudRate/GetDuplexMode
 *              -> Eth_Stm32_SetSpeedDuplex -> EthSM_TrcvLinkStateChg (+ user, + link hook)
 *
 * Bai 17: neu co switch hook (EthIf_Lsn_SetSwitchHooks), frame nhan di vao switch truoc
 * (UplinkRx), frame gui di qua host port cua switch (TxProcessFrame -> HostTx). Khong co hook:
 * EthIf chay y nhu bai 10.
 *
 * Bai 8, 9 khong goi EthIf_Init: khi do EthIf_MainFunctionRx/Tx van poll Eth controller 0 va chi
 * chuyen frame / xac nhan cho test hook (giong ban toi gian cu).
 */
#include "EthIf.h"
#include "Eth.h"
#include "EthTrcv.h"
#include "EthSM_Cbk.h"
#include <string.h>

typedef struct
{
  uint8  inUse;
  uint8  owner;     /* ETHIF_OWNER_NONE neu khong co */
  uint8  ifCtrl;    /* EthIfCtrl da xin buffer */
  uint8 *vlanTag;   /* tro toi 4 byte VLAN tag trong buffer (NULL_PTR neu khong VLAN) */
  uint8 *ethBuf;    /* dau payload Eth (gom VLAN tag neu co): cho switch hook (bai 17) */
} EthIf_TxBufInfoType;

typedef struct
{
  Eth_FrameType              frameType;
  EthIf_UlRxIndicationType   rx;
  EthIf_UlTxConfirmationType txConf;
  uint8                      used;
} EthIf_DynOwnerType;

static const EthIf_ConfigType *s_cfg = NULL_PTR;
static boolean s_init = FALSE;
static Eth_ModeType s_ctrlMode[ETHIF_MAX_CTRLS];
static EthTrcv_LinkStateType s_link[ETHIF_MAX_CTRLS];       /* link da bao len tren */
static uint8 s_ethActiveCnt[ETHIF_MAX_ETH_CTRLS];           /* so EthIfCtrl ACTIVE tren moi Eth ctrl */
static EthIf_TxBufInfoType s_txInfo[ETHIF_MAX_ETH_CTRLS][ETHIF_MAX_TX_BUFS];
static EthIf_DynOwnerType s_dyn[ETHIF_MAX_DYN_OWNERS];
static EthIf_Lsn_StatsType s_stats;

static EthIf_TestRxHookType         s_rxHook     = NULL_PTR;
static EthIf_TestTxConfHookType     s_txConfHook = NULL_PTR;
static EthIf_UlTrcvLinkStateChgType s_linkHook   = NULL_PTR;
static const EthIf_Lsn_SwitchHooksType *s_swHooks = NULL_PTR;   /* bai 17: switch (EthSwt) */

#define ETHIF_CHECK_CTRL(c)  ((s_init == TRUE) && ((c) < s_cfg->NumCtrls))

static void EthIf_DetError(void)
{
  s_stats.detErrors++;
}

/* ------------------------------------------------------------------ */
/* Bang owner                                                          */
/* ------------------------------------------------------------------ */

uint8 EthIf_Lsn_FindOwner(Eth_FrameType FrameType)
{
  uint8 i;

  if (s_init != TRUE)
  {
    return ETHIF_OWNER_NONE;
  }
  /* 1. Cau hinh tinh (EthIfFrameOwnerConfig) */
  for (i = 0U; i < s_cfg->NumFrameOwners; i++)
  {
    if (s_cfg->FrameOwner[i].FrameType == FrameType)
    {
      return s_cfg->FrameOwner[i].Owner;
    }
  }
  /* 2. Owner bai hoc dang ky luc chay (owner = NumOwners + i) */
  for (i = 0U; i < ETHIF_MAX_DYN_OWNERS; i++)
  {
    if ((s_dyn[i].used != 0U) && (s_dyn[i].frameType == FrameType))
    {
      return (uint8)(s_cfg->NumOwners + i);
    }
  }
  return ETHIF_OWNER_NONE;
}

static EthIf_UlRxIndicationType EthIf_OwnerRx(uint8 owner)
{
  if (owner < s_cfg->NumOwners)
  {
    return s_cfg->RxIndication[owner];
  }
  if ((owner >= s_cfg->NumOwners) && (owner < (uint8)(s_cfg->NumOwners + ETHIF_MAX_DYN_OWNERS)))
  {
    return s_dyn[owner - s_cfg->NumOwners].rx;
  }
  return NULL_PTR;
}

static EthIf_UlTxConfirmationType EthIf_OwnerTxConf(uint8 owner)
{
  if (owner < s_cfg->NumOwners)
  {
    return s_cfg->TxConfirmation[owner];
  }
  if ((owner >= s_cfg->NumOwners) && (owner < (uint8)(s_cfg->NumOwners + ETHIF_MAX_DYN_OWNERS)))
  {
    return s_dyn[owner - s_cfg->NumOwners].txConf;
  }
  return NULL_PTR;
}

Std_ReturnType EthIf_Lsn_RegisterFrameOwner(Eth_FrameType FrameType, EthIf_UlRxIndicationType RxInd,
                                            EthIf_UlTxConfirmationType TxConf)
{
  uint8 i;

  if ((s_init != TRUE) || (EthIf_Lsn_FindOwner(FrameType) != ETHIF_OWNER_NONE) ||
      (FrameType == ETHIF_FRAMETYPE_VLAN))
  {
    return E_NOT_OK;                                  /* da co owner, hoac 0x8100 (EthIf tu xu ly) */
  }
  for (i = 0U; i < ETHIF_MAX_DYN_OWNERS; i++)
  {
    if (s_dyn[i].used == 0U)
    {
      s_dyn[i].frameType = FrameType;
      s_dyn[i].rx        = RxInd;
      s_dyn[i].txConf    = TxConf;
      s_dyn[i].used      = 1U;
      return E_OK;
    }
  }
  return E_NOT_OK;
}

Std_ReturnType EthIf_Lsn_UnregisterFrameOwner(Eth_FrameType FrameType)
{
  uint8 i;

  for (i = 0U; i < ETHIF_MAX_DYN_OWNERS; i++)
  {
    if ((s_dyn[i].used != 0U) && (s_dyn[i].frameType == FrameType))
    {
      s_dyn[i].used = 0U;
      return E_OK;
    }
  }
  return E_NOT_OK;
}

/* ------------------------------------------------------------------ */
/* Khoi tao, che do controller                                          */
/* ------------------------------------------------------------------ */

void EthIf_Init(const EthIf_ConfigType *CfgPtr)
{
  uint8 i;

  if ((CfgPtr == NULL_PTR) || (CfgPtr->NumCtrls == 0U) || (CfgPtr->NumCtrls > ETHIF_MAX_CTRLS) ||
      (CfgPtr->NumOwners > ETHIF_NUM_STATIC_OWNERS))
  {
    EthIf_DetError();
    return;
  }
  s_cfg = CfgPtr;
  for (i = 0U; i < ETHIF_MAX_CTRLS; i++)
  {
    s_ctrlMode[i] = ETH_MODE_DOWN;
    s_link[i]     = ETHTRCV_LINK_STATE_DOWN;
  }
  memset(s_ethActiveCnt, 0, sizeof(s_ethActiveCnt));
  memset(s_txInfo, 0, sizeof(s_txInfo));
  memset(s_dyn, 0, sizeof(s_dyn));
  memset(&s_stats, 0, sizeof(s_stats));
  s_swHooks = NULL_PTR;                               /* khong co switch cho toi khi bai 17 gan */
  s_init = TRUE;
}

/* Bao link doi cho EthSM, cac user cau hinh, va hook bai hoc */
static void EthIf_NotifyLink(uint8 c, EthTrcv_LinkStateType ls)
{
  uint8 i;

  s_link[c] = ls;
  s_stats.linkState[c] = (ls == ETHTRCV_LINK_STATE_ACTIVE) ? 1U : 0U;
  if (ls == ETHTRCV_LINK_STATE_ACTIVE) { s_stats.linkUp++; } else { s_stats.linkDown++; }

  EthSM_TrcvLinkStateChg(c, ls);
  for (i = 0U; i < s_cfg->NumTrcvLinkStateChg; i++)
  {
    if (s_cfg->TrcvLinkStateChg[i] != NULL_PTR)
    {
      s_cfg->TrcvLinkStateChg[i](c, ls);
    }
  }
  if (s_linkHook != NULL_PTR)
  {
    s_linkHook(c, ls);
  }
}

Std_ReturnType EthIf_SetControllerMode(uint8 CtrlIdx, Eth_ModeType CtrlMode)
{
  const EthIf_CtrlConfigType *cc;
  Std_ReturnType ret = E_OK;

  if (!ETHIF_CHECK_CTRL(CtrlIdx) || ((CtrlMode != ETH_MODE_DOWN) && (CtrlMode != ETH_MODE_ACTIVE)))
  {
    EthIf_DetError();
    return E_NOT_OK;
  }
  cc = &s_cfg->Ctrl[CtrlIdx];
  if (cc->EthCtrlIdx >= ETHIF_MAX_ETH_CTRLS)
  {
    EthIf_DetError();
    return E_NOT_OK;
  }
  if (s_ctrlMode[CtrlIdx] == CtrlMode)
  {
    return E_OK;
  }

  if (CtrlMode == ETH_MODE_ACTIVE)
  {
    if (s_ethActiveCnt[cc->EthCtrlIdx] == 0U)
    {
      /* PHY truoc (no cap REF_CLK cho MAC tren module LAN8720A), MAC sau */
      if (cc->EthTrcvIdx != ETHIF_TRCV_NONE)
      {
        ret = EthTrcv_SetTransceiverMode(cc->EthTrcvIdx, ETHTRCV_MODE_ACTIVE);
      }
      if (ret == E_OK)
      {
        ret = Eth_SetControllerMode(cc->EthCtrlIdx, ETH_MODE_ACTIVE);
      }
    }
    if (ret == E_OK)
    {
      s_ethActiveCnt[cc->EthCtrlIdx]++;
      s_ctrlMode[CtrlIdx] = ETH_MODE_ACTIVE;
      s_link[CtrlIdx] = ETHTRCV_LINK_STATE_DOWN;      /* MainFunctionState se bao khi link len */
    }
  }
  else
  {
    if (s_ethActiveCnt[cc->EthCtrlIdx] > 0U)
    {
      s_ethActiveCnt[cc->EthCtrlIdx]--;
    }
    if (s_ethActiveCnt[cc->EthCtrlIdx] == 0U)
    {
      /* MAC truoc, PHY sau */
      ret = Eth_SetControllerMode(cc->EthCtrlIdx, ETH_MODE_DOWN);
      if (cc->EthTrcvIdx != ETHIF_TRCV_NONE)
      {
        (void)EthTrcv_SetTransceiverMode(cc->EthTrcvIdx, ETHTRCV_MODE_DOWN);
      }
    }
    s_ctrlMode[CtrlIdx] = ETH_MODE_DOWN;
    if (s_link[CtrlIdx] == ETHTRCV_LINK_STATE_ACTIVE)
    {
      EthIf_NotifyLink(CtrlIdx, ETHTRCV_LINK_STATE_DOWN);
    }
  }
  s_stats.ctrlMode[CtrlIdx] = (s_ctrlMode[CtrlIdx] == ETH_MODE_ACTIVE) ? 1U : 0U;
  return ret;
}

Std_ReturnType EthIf_GetControllerMode(uint8 CtrlIdx, Eth_ModeType *CtrlModePtr)
{
  if (!ETHIF_CHECK_CTRL(CtrlIdx) || (CtrlModePtr == NULL_PTR))
  {
    EthIf_DetError();
    return E_NOT_OK;
  }
  *CtrlModePtr = s_ctrlMode[CtrlIdx];
  return E_OK;
}

void EthIf_GetPhysAddr(uint8 CtrlIdx, uint8 *PhysAddrPtr)
{
  if (!ETHIF_CHECK_CTRL(CtrlIdx) || (PhysAddrPtr == NULL_PTR))
  {
    EthIf_DetError();
    return;
  }
  Eth_GetPhysAddr(s_cfg->Ctrl[CtrlIdx].EthCtrlIdx, PhysAddrPtr);
}

Std_ReturnType EthIf_GetVlanId(uint8 CtrlIdx, uint16 *VlanIdPtr)
{
  if (!ETHIF_CHECK_CTRL(CtrlIdx) || (VlanIdPtr == NULL_PTR))
  {
    EthIf_DetError();
    return E_NOT_OK;
  }
  if (s_cfg->Ctrl[CtrlIdx].VlanId == ETHIF_VLAN_NONE)
  {
    return E_NOT_OK;                                  /* controller khong co VLAN */
  }
  *VlanIdPtr = s_cfg->Ctrl[CtrlIdx].VlanId;
  return E_OK;
}

/* ------------------------------------------------------------------ */
/* Gui                                                                  */
/* ------------------------------------------------------------------ */

BufReq_ReturnType EthIf_ProvideTxBuffer(uint8 CtrlIdx, Eth_FrameType FrameType, uint8 Priority,
                                        Eth_BufIdxType *BufIdxPtr, uint8 **BufPtr, uint16 *LenBytePtr)
{
  const EthIf_CtrlConfigType *cc;
  boolean vlan;
  uint16 len;
  uint8 *p = NULL_PTR;
  Eth_BufIdxType idx = 0U;
  BufReq_ReturnType r;
  uint16 extra = 0U;                                  /* byte switch can them (tail tag), bai 17 */

  if (!ETHIF_CHECK_CTRL(CtrlIdx) || (BufIdxPtr == NULL_PTR) || (BufPtr == NULL_PTR) || (LenBytePtr == NULL_PTR))
  {
    EthIf_DetError();
    return BUFREQ_E_NOT_OK;
  }
  if (s_ctrlMode[CtrlIdx] != ETH_MODE_ACTIVE)
  {
    return BUFREQ_E_NOT_OK;
  }
  cc = &s_cfg->Ctrl[CtrlIdx];
  vlan = (cc->VlanId != ETHIF_VLAN_NONE) ? TRUE : FALSE;

  len = (uint16)(*LenBytePtr + (vlan ? 4U : 0U));     /* VLAN: xin them 4 byte cho tag */
  if ((s_swHooks != NULL_PTR) && (s_swHooks->TxAdaptBufferLength != NULL_PTR))
  {
    uint16 adapted = len;
    /* SWS: EthSwt_EthTxAdaptBufferLength - xin them cho cho tag quan ly cua switch */
    if ((s_swHooks->TxAdaptBufferLength(&adapted) == E_OK) && (adapted >= len))
    {
      extra = (uint16)(adapted - len);
      len = adapted;
    }
  }
  r = Eth_ProvideTxBuffer(cc->EthCtrlIdx, Priority, &idx, &p, &len);
  if (r == BUFREQ_E_OVFL)
  {
    uint16 over = (uint16)((vlan ? 4U : 0U) + extra);
    *LenBytePtr = (len > over) ? (uint16)(len - over) : 0U;   /* bao kich thuoc lon nhat co the xin */
    return r;
  }
  if (r != BUFREQ_OK)
  {
    if (r == BUFREQ_E_BUSY) { s_stats.txBusy++; }
    return r;
  }
  if (idx >= ETHIF_MAX_TX_BUFS)
  {
    (void)Eth_Transmit(cc->EthCtrlIdx, idx, FrameType, FALSE, 0U, p);   /* tra lai, khong gui */
    EthIf_DetError();
    return BUFREQ_E_NOT_OK;
  }

  s_txInfo[cc->EthCtrlIdx][idx].inUse   = 1U;
  s_txInfo[cc->EthCtrlIdx][idx].owner   = EthIf_Lsn_FindOwner(FrameType);
  s_txInfo[cc->EthCtrlIdx][idx].ifCtrl  = CtrlIdx;
  s_txInfo[cc->EthCtrlIdx][idx].vlanTag = NULL_PTR;
  s_txInfo[cc->EthCtrlIdx][idx].ethBuf  = p;
  if (vlan)
  {
    /* 802.1Q: [TCI: PCP(3) DEI(1) VID(12)] [EtherType ben trong]; TPID 0x8100 do Eth_Transmit ghi */
    uint16 tci = (uint16)(((uint16)(Priority & 0x7U) << 13) | (cc->VlanId & 0x0FFFU));
    p[0] = (uint8)(tci >> 8);
    p[1] = (uint8)(tci & 0xFFU);
    p[2] = (uint8)(FrameType >> 8);
    p[3] = (uint8)(FrameType & 0xFFU);
    s_txInfo[cc->EthCtrlIdx][idx].vlanTag = p;
    p = &p[4];
  }
  *BufIdxPtr  = idx;
  *BufPtr     = p;
  *LenBytePtr = (uint16)(len - (vlan ? 4U : 0U) - extra);
  return BUFREQ_OK;
}

Std_ReturnType EthIf_Transmit(uint8 CtrlIdx, Eth_BufIdxType BufIdx, Eth_FrameType FrameType,
                              boolean TxConfirmation, uint16 LenByte, const uint8 *PhysAddrPtr)
{
  const EthIf_CtrlConfigType *cc;
  EthIf_TxBufInfoType *ti;
  Std_ReturnType ret;
  Eth_FrameType ethType;
  uint16 ethLen;

  if (!ETHIF_CHECK_CTRL(CtrlIdx) || (PhysAddrPtr == NULL_PTR) || (BufIdx >= ETHIF_MAX_TX_BUFS))
  {
    EthIf_DetError();
    return E_NOT_OK;
  }
  cc = &s_cfg->Ctrl[CtrlIdx];
  ti = &s_txInfo[cc->EthCtrlIdx][BufIdx];
  if ((ti->inUse == 0U) || (ti->ifCtrl != CtrlIdx))
  {
    EthIf_DetError();
    return E_NOT_OK;
  }

  if (LenByte == 0U)
  {
    ret = Eth_Transmit(cc->EthCtrlIdx, BufIdx, FrameType, FALSE, 0U, PhysAddrPtr);  /* tra buffer */
    ti->inUse = 0U;
    if ((s_swHooks != NULL_PTR) && (s_swHooks->TxFinishedIndication != NULL_PTR))
    {
      (void)s_swHooks->TxFinishedIndication(cc->EthCtrlIdx, BufIdx);
    }
    return ret;
  }

  if (ti->vlanTag != NULL_PTR)
  {
    ti->vlanTag[2] = (uint8)(FrameType >> 8);         /* EtherType ben trong co the khac luc xin buffer */
    ti->vlanTag[3] = (uint8)(FrameType & 0xFFU);
    ethType = ETHIF_FRAMETYPE_VLAN;
    ethLen  = (uint16)(LenByte + 4U);
  }
  else
  {
    ethType = FrameType;
    ethLen  = LenByte;
  }

  /* Bai 17: co switch -> frame di vao host port cua switch truoc (SWS: EthSwt_EthTxProcessFrame
   * gan tag quan ly; o day switch mem quyet dinh luon cong ra). */
  if ((s_swHooks != NULL_PTR) && (s_swHooks->HostTx != NULL_PTR) && (ti->ethBuf != NULL_PTR))
  {
    uint8 *d = ti->ethBuf;
    boolean toUplink;

    if (s_swHooks->TxProcessFrame != NULL_PTR)
    {
      (void)s_swHooks->TxProcessFrame(cc->EthCtrlIdx, BufIdx, &d, &ethLen);
    }
    toUplink = s_swHooks->HostTx(cc->EthCtrlIdx, BufIdx, ethType, PhysAddrPtr, d, &ethLen);
    if (s_swHooks->TxFinishedIndication != NULL_PTR)
    {
      (void)s_swHooks->TxFinishedIndication(cc->EthCtrlIdx, BufIdx);
    }
    if (toUplink != TRUE)
    {
      EthIf_UlTxConfirmationType f;
      (void)Eth_Transmit(cc->EthCtrlIdx, BufIdx, ethType, FALSE, 0U, PhysAddrPtr);  /* tra buffer Eth */
      ti->inUse = 0U;
      ti->owner = EthIf_Lsn_FindOwner(FrameType);
      if (ti->owner < ETHIF_MAX_OWNERS) { s_stats.txPerOwner[ti->owner]++; }
      s_stats.swTxInternal++;
      f = (TxConfirmation == TRUE) ? EthIf_OwnerTxConf(ti->owner) : NULL_PTR;
      if (f != NULL_PTR)
      {
        f(CtrlIdx, BufIdx, E_OK);                     /* da giao cho switch = "da gui" */
      }
      return E_OK;
    }
  }

  ret = Eth_Transmit(cc->EthCtrlIdx, BufIdx, ethType, TxConfirmation, ethLen, PhysAddrPtr);

  if (ret == E_OK)
  {
    ti->owner = EthIf_Lsn_FindOwner(FrameType);
    if (ti->owner < ETHIF_MAX_OWNERS) { s_stats.txPerOwner[ti->owner]++; }
    if (TxConfirmation == FALSE)
    {
      ti->inUse = 0U;                                 /* Eth se khong goi TxConfirmation cho buffer nay */
    }
  }
  return ret;
}

void EthIf_TxConfirmation(uint8 CtrlIdx, Eth_BufIdxType BufIdx, Std_ReturnType Result)
{
  EthIf_TxBufInfoType *ti;
  EthIf_UlTxConfirmationType f;

  if (s_txConfHook != NULL_PTR)
  {
    s_txConfHook(CtrlIdx, BufIdx, Result);
  }
  if ((s_init != TRUE) || (CtrlIdx >= ETHIF_MAX_ETH_CTRLS) || (BufIdx >= ETHIF_MAX_TX_BUFS))
  {
    return;
  }
  if (Result == E_OK) { s_stats.txConfOk++; } else { s_stats.txConfErr++; }

  ti = &s_txInfo[CtrlIdx][BufIdx];
  if (ti->inUse == 0U)
  {
    return;
  }
  ti->inUse = 0U;
  f = EthIf_OwnerTxConf(ti->owner);
  if (f != NULL_PTR)
  {
    f(ti->ifCtrl, BufIdx, Result);                    /* bao theo chi so EthIfCtrl, khong phai Eth ctrl */
  }
}

/* ------------------------------------------------------------------ */
/* Nhan                                                                 */
/* ------------------------------------------------------------------ */

/* Phan phoi 1 frame toi owner (VLAN -> EthIfCtrl -> EtherType -> owner) */
static void EthIf_DistributeRx(uint8 CtrlIdx, Eth_FrameType FrameType, boolean IsBroadcast,
                               const uint8 *PhysAddrPtr, const Eth_DataType *DataPtr, uint16 LenByte)
{
  uint8 c, owner;
  uint16 vid = ETHIF_VLAN_NONE;
  EthIf_UlRxIndicationType f;

  s_stats.rxTotal++;
  switch (FrameType)
  {
    case ETHIF_FRAMETYPE_IPV4: s_stats.rxIpv4++; break;
    case ETHIF_FRAMETYPE_ARP:  s_stats.rxArp++;  break;
    case ETHIF_FRAMETYPE_IPV6: s_stats.rxIpv6++; break;
    case ETHIF_FRAMETYPE_VLAN: s_stats.rxVlan++; break;
    default:                   s_stats.rxOther++; break;
  }

  /* 1. Frame co tag 802.1Q: doc VID, lay EtherType ben trong, bo 4 byte tag */
  if (FrameType == ETHIF_FRAMETYPE_VLAN)
  {
    if (LenByte < 4U)
    {
      s_stats.rxCtrlDown++;
      return;
    }
    vid = (uint16)((((uint16)DataPtr[0] << 8) | DataPtr[1]) & 0x0FFFU);
    FrameType = (Eth_FrameType)(((uint16)DataPtr[2] << 8) | DataPtr[3]);
    DataPtr = &DataPtr[4];
    LenByte = (uint16)(LenByte - 4U);
  }

  /* 2. Tim EthIfCtrl: cung Eth controller va cung VLAN (hoac cung "khong VLAN") */
  for (c = 0U; c < s_cfg->NumCtrls; c++)
  {
    if ((s_cfg->Ctrl[c].EthCtrlIdx == CtrlIdx) && (s_cfg->Ctrl[c].VlanId == vid))
    {
      break;
    }
  }
  if ((c >= s_cfg->NumCtrls) || (s_ctrlMode[c] != ETH_MODE_ACTIVE))
  {
    s_stats.rxCtrlDown++;
    return;
  }

  /* 3. Tim owner theo EtherType va chuyen len */
  owner = EthIf_Lsn_FindOwner(FrameType);
  f = (owner != ETHIF_OWNER_NONE) ? EthIf_OwnerRx(owner) : NULL_PTR;
  if (f == NULL_PTR)
  {
    s_stats.rxNoOwner++;
    s_stats.lastNoOwnerType = FrameType;
    return;
  }
  if (owner < ETHIF_MAX_OWNERS) { s_stats.rxPerOwner[owner]++; }
  f(c, FrameType, IsBroadcast, PhysAddrPtr, DataPtr, LenByte);
}

void EthIf_RxIndication(uint8 CtrlIdx, Eth_FrameType FrameType, boolean IsBroadcast,
                        const uint8 *PhysAddrPtr, const Eth_DataType *DataPtr, uint16 LenByte)
{
  if (s_rxHook != NULL_PTR)
  {
    s_rxHook(CtrlIdx, FrameType, IsBroadcast, PhysAddrPtr, DataPtr, LenByte);
  }
  if ((s_init != TRUE) || (DataPtr == NULL_PTR) || (PhysAddrPtr == NULL_PTR))
  {
    return;
  }
  /* Bai 17: frame tu day vao cong vat ly cua switch mem; switch se giao lai qua HostRxIndication */
  if ((s_swHooks != NULL_PTR) && (s_swHooks->UplinkRx != NULL_PTR))
  {
    if (s_swHooks->UplinkRx(CtrlIdx, FrameType, IsBroadcast, PhysAddrPtr, DataPtr, LenByte) == TRUE)
    {
      s_stats.swUplinkRx++;
      return;
    }
  }
  EthIf_DistributeRx(CtrlIdx, FrameType, IsBroadcast, PhysAddrPtr, DataPtr, LenByte);
}

void EthIf_Lsn_HostRxIndication(uint8 EthCtrlIdx, Eth_BufIdxType BufIdx, Eth_FrameType FrameType,
                                boolean IsBroadcast, const uint8 *PhysAddrPtr, const Eth_DataType *DataPtr,
                                uint16 LenByte)
{
  const uint8 *d = DataPtr;
  uint16 len = LenByte;
  boolean mgmtOnly = FALSE;

  if ((s_init != TRUE) || (DataPtr == NULL_PTR) || (PhysAddrPtr == NULL_PTR))
  {
    return;
  }
  s_stats.swHostRx++;
  /* SWS: EthIf goi EthSwt_EthRxProcessFrame truoc khi phan phoi (bo tag, lay cong vao) */
  if ((s_swHooks != NULL_PTR) && (s_swHooks->RxProcessFrame != NULL_PTR))
  {
    if (s_swHooks->RxProcessFrame(EthCtrlIdx, BufIdx, &d, &len, &mgmtOnly) != E_OK)
    {
      s_stats.swRxTagErr++;
      mgmtOnly = TRUE;                                /* khong phan phoi frame co tag hong */
    }
  }
  if (mgmtOnly != TRUE)
  {
    EthIf_DistributeRx(EthCtrlIdx, FrameType, IsBroadcast, PhysAddrPtr, d, len);
  }
  if ((s_swHooks != NULL_PTR) && (s_swHooks->RxFinishedIndication != NULL_PTR))
  {
    (void)s_swHooks->RxFinishedIndication(EthCtrlIdx, BufIdx);
  }
}

void EthIf_Lsn_SetSwitchHooks(const EthIf_Lsn_SwitchHooksType *Hooks)
{
  s_swHooks = Hooks;
}

/* ------------------------------------------------------------------ */
/* Main functions                                                       */
/* ------------------------------------------------------------------ */

void EthIf_MainFunctionRx(void)
{
  uint8 e;
  uint32 maxFrames = (s_init == TRUE) ? s_cfg->RxFramesPerCall : 8U;

  for (e = 0U; e < ETH_MAX_CTRLS_SUPPORTED; e++)
  {
    Eth_RxStatusType st = ETH_NOT_RECEIVED;
    uint32 n = 0U;
    /* Goi Eth_Receive toi khi het frame, nhung gioi han so frame moi lan de khong block lau */
    do
    {
      Eth_Receive(e, 0U, &st);
      n++;
    } while ((st == ETH_RECEIVED_MORE_DATA_AVAILABLE) && (n < maxFrames));
  }
}

void EthIf_MainFunctionTx(void)
{
  uint8 e;

  for (e = 0U; e < ETH_MAX_CTRLS_SUPPORTED; e++)
  {
    Eth_TxConfirmation(e);
  }
}

void EthIf_MainFunctionState(void)
{
  uint8 c;

  if (s_init != TRUE)
  {
    return;
  }
  for (c = 0U; c < s_cfg->NumCtrls; c++)
  {
    const EthIf_CtrlConfigType *cc = &s_cfg->Ctrl[c];
    EthTrcv_LinkStateType ls;

    if ((s_ctrlMode[c] != ETH_MODE_ACTIVE) || (cc->EthTrcvIdx == ETHIF_TRCV_NONE))
    {
      continue;
    }
    if (EthTrcv_GetLinkState(cc->EthTrcvIdx, &ls) != E_OK)
    {
      continue;
    }
    if ((ls == ETHTRCV_LINK_STATE_ACTIVE) && (s_link[c] != ETHTRCV_LINK_STATE_ACTIVE))
    {
      EthTrcv_BaudRateType b;
      EthTrcv_DuplexModeType d;
      /* Chi bao "link len" khi da biet toc do: MAC phai chay cung nhip voi PHY truoc */
      if ((EthTrcv_GetBaudRate(cc->EthTrcvIdx, &b) == E_OK) &&
          (EthTrcv_GetDuplexMode(cc->EthTrcvIdx, &d) == E_OK))
      {
        if (Eth_Stm32_SetSpeedDuplex(cc->EthCtrlIdx, b, d) == E_OK)
        {
          s_stats.speedSync++;
        }
        EthIf_NotifyLink(c, ETHTRCV_LINK_STATE_ACTIVE);
      }
      /* else: AN chua xong, lan sau hoi lai */
    }
    else if ((ls == ETHTRCV_LINK_STATE_DOWN) && (s_link[c] == ETHTRCV_LINK_STATE_ACTIVE))
    {
      EthIf_NotifyLink(c, ETHTRCV_LINK_STATE_DOWN);
    }
    else
    {
      /* khong doi */
    }
  }
}

/* ------------------------------------------------------------------ */
/* MII, hook, thong ke                                                  */
/* ------------------------------------------------------------------ */

Std_ReturnType EthIf_ReadMii(uint8 CtrlIdx, uint8 TrcvIdx, uint8 RegIdx, uint16 *RegValPtr)
{
  return Eth_ReadMii(CtrlIdx, TrcvIdx, RegIdx, RegValPtr);
}

Std_ReturnType EthIf_WriteMii(uint8 CtrlIdx, uint8 TrcvIdx, uint8 RegIdx, uint16 RegVal)
{
  return Eth_WriteMii(CtrlIdx, TrcvIdx, RegIdx, RegVal);
}

void EthIf_SetTestHooks(EthIf_TestRxHookType RxHook, EthIf_TestTxConfHookType TxConfHook)
{
  s_rxHook     = RxHook;
  s_txConfHook = TxConfHook;
}

void EthIf_SetLinkHook(EthIf_UlTrcvLinkStateChgType LinkHook)
{
  s_linkHook = LinkHook;
}

const EthIf_Lsn_StatsType *EthIf_Lsn_GetStats(void)
{
  return &s_stats;
}

void EthIf_Lsn_ResetStats(void)
{
  uint8 c;
  uint8 ls[ETHIF_MAX_CTRLS], cm[ETHIF_MAX_CTRLS];

  for (c = 0U; c < ETHIF_MAX_CTRLS; c++) { ls[c] = s_stats.linkState[c]; cm[c] = s_stats.ctrlMode[c]; }
  memset(&s_stats, 0, sizeof(s_stats));
  for (c = 0U; c < ETHIF_MAX_CTRLS; c++) { s_stats.linkState[c] = ls[c]; s_stats.ctrlMode[c] = cm[c]; }
}
