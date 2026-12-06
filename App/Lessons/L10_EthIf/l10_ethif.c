/*
 * l10_ethif.c - Bai 10: EthIf day du. lwIP (qua lop TcpIp) chay hoan toan tren Eth -> EthIf.
 * Ly thuyet: docs/lesson10-ethif.html, muc 9 la bai tap.
 *
 * L10_Init gianh khoi ETH giong bai 8, 9 roi dung ca chong Bsw muc TCPIP:
 *   App_SetNetworkStackRunning(false) -> HAL_ETH_Stop -> BswStack_Init(TCPIP)
 *   (Eth_Init, EthTrcv_Init, EthIf_Init, TcpIp_Init) -> EthIf_SetControllerMode(0, ACTIVE).
 * Chua co EthSM (bai 11): L10_LinkHook dong vai "EthSM thu nho": link len -> TcpIp ONLINE,
 * link xuong -> TcpIp ONHOLD. Ket qua: "ping 192.168.0.110" chay lai, nhung moi frame di qua
 * Eth_Receive -> EthIf_RxIndication -> TcpIp_RxIndication -> lwIP, va nguoc lai.
 *
 * Bien xem trong Live Expressions:
 *   l10_init_ok          : 1 = EthIf_SetControllerMode(ACTIVE) thanh cong
 *   l10_ctrl_mode        : 0 = DOWN, 1 = ACTIVE (EthIfCtrl 0)
 *   l10_link             : 1 = EthIf da bao link ACTIVE (sau khi dong bo toc do MAC)
 *   l10_tcpip_state      : 0 ONLINE, 1 ONHOLD, 2 OFFLINE, 3 STARTUP (TcpIp_StateType)
 *   l10_ip[4]            : dia chi IP (vi du 192.168.0.110)
 *   l10_rx_ipv4, l10_rx_arp, l10_rx_ipv6, l10_rx_other : EthIf dem frame theo EtherType
 *   l10_rx_no_owner      : frame bi bo vi EtherType khong co owner
 *   l10_last_no_owner    : EtherType cuoi cung bi bo (Hex) - de biet LAN cua ban co gi
 *   l10_rx_tcpip, l10_tx_tcpip : frame EthIf chuyen cho / nhan tu owner TcpIp
 *   l10_tcpip_rx, l10_tcpip_tx, l10_tcpip_drop, l10_tx_busy : thong ke lop TcpIp
 *   l10_link_up, l10_link_down, l10_speed_sync : so lan EthIf bao link / goi Eth_Stm32_SetSpeedDuplex
 *   l10_user_type        : EtherType cho owner tu dang ky (mac dinh 0x86DD = IPv6)
 *   l10_user_registered  : 1 = da dang ky owner cho l10_user_type
 *   l10_user_rx, l10_user_last_len, l10_user_last_src[6] : frame owner tu dang ky nhan duoc
 *   l10_user_tx, l10_user_txconf : frame owner gui / TxConfirmation ve owner
 *   l10_own_ok, l10_own_bad   : bai 10.4 - so L10_LookupOwner voi EthIf_Lsn_FindOwner
 *   l10_copy_ok, l10_copy_bad : bai 10.5 - so L10_CopyFromPbuf voi pbuf_copy_partial (lenh 5)
 *
 * l10_cmd (ghi so, tu ve 0 khi xong):
 *   1 = EthIf_SetControllerMode(0, DOWN)   (PHY power down, link rot)
 *   2 = EthIf_SetControllerMode(0, ACTIVE)
 *   3 = dang ky owner cho EtherType l10_user_type  (EthIf_Lsn_RegisterFrameOwner)
 *   4 = go owner do
 *   5 = chay tu kiem tra bai 10.5 (chep pbuf chuoi)
 *   6 = gui 1 frame broadcast EtherType 0x88B5 qua EthIf (TxConfirmation = TRUE)
 *   9 = xoa bo dem
 */
#include "l10_ethif.h"
#include "app_main.h"
#include "main.h"
#include "BswStack.h"
#include "EthIf.h"
#include "TcpIp.h"
#include "lwip/pbuf.h"
#include <string.h>

#define L10_CTRL         EthIfConf_EthIfController_EthIfCtrl0
#define L10_ETYPE_TEST   0x88B5U   /* IEEE 802 Local Experimental EtherType 1 */
#define L10_ETYPE_TEST2  0x88B6U   /* Local Experimental EtherType 2 */

extern ETH_HandleTypeDef heth;

volatile uint32_t l10_init_ok = 0, l10_ctrl_mode = 0, l10_link = 0, l10_tcpip_state = 2;
volatile uint8_t  l10_ip[4];
volatile uint32_t l10_rx_ipv4 = 0, l10_rx_arp = 0, l10_rx_ipv6 = 0, l10_rx_other = 0;
volatile uint32_t l10_rx_no_owner = 0, l10_last_no_owner = 0;
volatile uint32_t l10_rx_tcpip = 0, l10_tx_tcpip = 0;
volatile uint32_t l10_tcpip_rx = 0, l10_tcpip_tx = 0, l10_tcpip_drop = 0, l10_tx_busy = 0;
volatile uint32_t l10_link_up = 0, l10_link_down = 0, l10_speed_sync = 0;
volatile uint32_t l10_user_type = 0x86DDU, l10_user_registered = 0;
volatile uint32_t l10_user_rx = 0, l10_user_last_len = 0;
volatile uint8_t  l10_user_last_src[6];
volatile uint32_t l10_user_tx = 0, l10_user_txconf = 0;
volatile uint32_t l10_own_ok = 0, l10_own_bad = 0;
volatile uint32_t l10_copy_ok = 0, l10_copy_bad = 0;
volatile uint32_t l10_cmd = 0;

static uint16_t s_regType = 0U;     /* EtherType dang dang ky (0 = chua) */
static uint32_t s_tickObs = 0U;
static uint8_t  s_cpA[1300], s_cpB[1300];

/* ===================== BAI 10.4: tra owner theo EtherType ===================== */

/* Ban sao cau hinh EthIfFrameOwnerConfig (EthIf_Cfg.c) de ban tu tra cuu */
typedef struct { uint16_t frameType; uint8_t owner; } L10_OwnerEntry;
static const L10_OwnerEntry L10_OWNERS[] =
{
  { 0x0800U, ETHIF_OWNER_TCPIP },   /* IPv4 -> TcpIp */
  { 0x0806U, ETHIF_OWNER_TCPIP },   /* ARP  -> TcpIp */
};
#define L10_NUM_OWNERS  (sizeof(L10_OWNERS) / sizeof(L10_OWNERS[0]))
/* Owner dong do lenh 3 dang ky: EthIf cap chi so = so owner tinh (1) + vi tri trong bang dong (0) */
#define L10_DYN_OWNER   ((uint8_t)ETHIF_NUM_STATIC_OWNERS)

/* Tra chi so owner cua frameType, hoac ETHIF_OWNER_NONE neu khong ai nhan.
 * Thu tu tra cuu giong EthIf: bang tinh L10_OWNERS truoc, roi owner dong (s_regType, L10_DYN_OWNER). */
static uint8_t L10_LookupOwner(uint16_t frameType)
{
  /* TODO */
  (void)frameType;
  (void)L10_OWNERS;
  return ETHIF_OWNER_NONE;
}

/* ===================== BAI 10.5: chep du lieu tu chuoi pbuf ===================== */

/* Chep len byte cua chuoi pbuf p, bat dau tu vi tri offset (tinh tren ca chuoi), vao dst.
 * Tra so byte da chep (it hon len neu chuoi ngan hon). Day la viec TcpIp_LinkOutput lam
 * (bang pbuf_copy_partial) de dua payload vao buffer cua EthIf_ProvideTxBuffer. */
static uint16_t L10_CopyFromPbuf(const struct pbuf *p, uint16_t offset, uint8_t *dst, uint16_t len)
{
  /* TODO */
  (void)p; (void)offset; (void)dst; (void)len;
  return 0U;
}

/* ============================================================================================== */

static void L10_RxHook(uint8 CtrlIdx, Eth_FrameType FrameType, boolean IsBroadcast,
                       const uint8 *PhysAddrPtr, const Eth_DataType *DataPtr, uint16 LenByte)
{
  (void)CtrlIdx; (void)IsBroadcast; (void)PhysAddrPtr; (void)DataPtr; (void)LenByte;
  /* Bai 10.4: so sanh voi EthIf (chay cho moi frame, truoc khi EthIf phan phoi) */
  if (L10_LookupOwner(FrameType) == EthIf_Lsn_FindOwner(FrameType)) l10_own_ok++;
  else l10_own_bad++;
}

static void L10_TxConfHook(uint8 CtrlIdx, Eth_BufIdxType BufIdx, Std_ReturnType Result)
{
  (void)CtrlIdx; (void)BufIdx; (void)Result;
}

/* "EthSM thu nho": bai 11 thay ham nay bang EthSM that */
static void L10_LinkHook(uint8 CtrlIdx, EthTrcv_LinkStateType Link)
{
  (void)TcpIp_RequestComMode(CtrlIdx, (Link == ETHTRCV_LINK_STATE_ACTIVE) ? TCPIP_STATE_ONLINE : TCPIP_STATE_ONHOLD);
}

/* Owner tu dang ky: dem frame; voi EtherType thu nghiem thi gui tra lai cho ben gui */
static void L10_UserRx(uint8 CtrlIdx, Eth_FrameType FrameType, boolean IsBroadcast,
                       const uint8 *PhysAddrPtr, const uint8 *DataPtr, uint16 LenByte)
{
  uint8_t i;
  (void)IsBroadcast;

  l10_user_rx++;
  l10_user_last_len = LenByte;
  for (i = 0; i < 6U; i++) l10_user_last_src[i] = PhysAddrPtr[i];

  /* Chi echo EtherType thu nghiem: echo IPv6 se lam PC tuong dia chi bi trung (DAD) */
  if (FrameType == L10_ETYPE_TEST || FrameType == L10_ETYPE_TEST2)
  {
    Eth_BufIdxType idx;
    uint8 *buf;
    uint16 len = LenByte;
    if (EthIf_ProvideTxBuffer(CtrlIdx, FrameType, 0U, &idx, &buf, &len) == BUFREQ_OK)
    {
      memcpy(buf, DataPtr, LenByte);   /* DataPtr chi hop le trong callback: chep ngay */
      if (EthIf_Transmit(CtrlIdx, idx, FrameType, TRUE, LenByte, PhysAddrPtr) == E_OK) l10_user_tx++;
    }
  }
}

static void L10_UserTxConf(uint8 CtrlIdx, Eth_BufIdxType BufIdx, Std_ReturnType Result)
{
  (void)CtrlIdx; (void)BufIdx;
  if (Result == E_OK) l10_user_txconf++;
}

static void L10_SendTestFrame(void)
{
  static const char txt[] = "EthIf_Transmit test frame (bai 10)";
  static const uint8 bc[6] = { 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU };
  Eth_BufIdxType idx;
  uint8 *buf;
  uint16 len = (uint16)sizeof(txt);

  if (EthIf_ProvideTxBuffer(L10_CTRL, L10_ETYPE_TEST, 0U, &idx, &buf, &len) == BUFREQ_OK)
  {
    memcpy(buf, txt, sizeof(txt));
    if (EthIf_Transmit(L10_CTRL, idx, L10_ETYPE_TEST, TRUE, (uint16)sizeof(txt), bc) == E_OK) l10_user_tx++;
  }
}

/* Bai 10.5: tao chuoi pbuf ~1200 byte (nhieu pbuf PBUF_POOL ~592 byte), so ham cua ban voi lwIP */
static void L10_CopySelfTest(void)
{
  static const uint16_t offs[] = { 0U, 14U, 100U, 580U, 600U, 1190U };
  static const uint16_t lens[] = { 14U, 586U, 1000U, 30U, 600U, 50U };
  struct pbuf *p = pbuf_alloc(PBUF_RAW, 1200U, PBUF_POOL);
  uint16_t i, k;

  if (p == NULL) { l10_copy_bad++; return; }
  for (i = 0; i < 1200U; i++)
  {
    uint8_t v = (uint8_t)(i * 7U + 3U);
    (void)pbuf_take_at(p, &v, 1U, i);
  }
  for (k = 0; k < sizeof(offs) / sizeof(offs[0]); k++)
  {
    uint16_t na, nb;
    memset(s_cpA, 0xAA, sizeof(s_cpA));
    memset(s_cpB, 0xAA, sizeof(s_cpB));
    na = L10_CopyFromPbuf(p, offs[k], s_cpA, lens[k]);
    nb = pbuf_copy_partial(p, s_cpB, lens[k], offs[k]);   /* lens[k] co the vuot cuoi chuoi */
    if (na == nb && memcmp(s_cpA, s_cpB, sizeof(s_cpA)) == 0) l10_copy_ok++;
    else l10_copy_bad++;
  }
  pbuf_free(p);
}

static void L10_Observe(void)
{
  const EthIf_Lsn_StatsType *es = EthIf_Lsn_GetStats();
  const TcpIp_Lsn_DiagType *td = TcpIp_Lsn_GetDiag();
  uint32_t ip = td->ipAddr;

  l10_ctrl_mode = es->ctrlMode[L10_CTRL];
  l10_link = es->linkState[L10_CTRL];
  l10_tcpip_state = (uint32_t)td->state;
  l10_ip[0] = (uint8_t)(ip & 0xFFU);          /* lwIP luu IP theo thu tu mang trong bo nho */
  l10_ip[1] = (uint8_t)((ip >> 8) & 0xFFU);
  l10_ip[2] = (uint8_t)((ip >> 16) & 0xFFU);
  l10_ip[3] = (uint8_t)((ip >> 24) & 0xFFU);
  l10_rx_ipv4 = es->rxIpv4; l10_rx_arp = es->rxArp; l10_rx_ipv6 = es->rxIpv6; l10_rx_other = es->rxOther;
  l10_rx_no_owner = es->rxNoOwner; l10_last_no_owner = es->lastNoOwnerType;
  l10_rx_tcpip = es->rxPerOwner[ETHIF_OWNER_TCPIP];
  l10_tx_tcpip = es->txPerOwner[ETHIF_OWNER_TCPIP];
  l10_link_up = es->linkUp; l10_link_down = es->linkDown; l10_speed_sync = es->speedSync;
  l10_tcpip_rx = td->rxFrames; l10_tcpip_tx = td->txFrames; l10_tcpip_drop = td->rxDropped;
  l10_tx_busy = td->txBusy + es->txBusy;
}

void L10_Init(void)
{
  App_SetNetworkStackRunning(false);   /* MX_LWIP_Process + EthDiag ngung chay */
  (void)HAL_ETH_Stop(&heth);

  BswStack_Init(BSWSTACK_LEVEL_TCPIP);
  EthIf_SetTestHooks(L10_RxHook, L10_TxConfHook);
  EthIf_SetLinkHook(L10_LinkHook);
  l10_init_ok = (EthIf_SetControllerMode(L10_CTRL, ETH_MODE_ACTIVE) == E_OK) ? 1U : 0U;
  s_tickObs = HAL_GetTick();
  L10_Observe();
}

void L10_MainFunction(void)
{
  switch (l10_cmd)
  {
    case 1: (void)EthIf_SetControllerMode(L10_CTRL, ETH_MODE_DOWN); break;
    case 2: (void)EthIf_SetControllerMode(L10_CTRL, ETH_MODE_ACTIVE); break;
    case 3:
      if (s_regType == 0U &&
          EthIf_Lsn_RegisterFrameOwner((Eth_FrameType)l10_user_type, L10_UserRx, L10_UserTxConf) == E_OK)
      {
        s_regType = (uint16_t)l10_user_type;
        l10_user_registered = 1U;
      }
      break;
    case 4:
      if (s_regType != 0U)
      {
        (void)EthIf_Lsn_UnregisterFrameOwner(s_regType);
        s_regType = 0U;
        l10_user_registered = 0U;
      }
      break;
    case 5: L10_CopySelfTest(); break;
    case 6: L10_SendTestFrame(); break;
    case 9:
      EthIf_Lsn_ResetStats();
      l10_user_rx = l10_user_tx = l10_user_txconf = 0;
      l10_own_ok = l10_own_bad = l10_copy_ok = l10_copy_bad = 0;
      break;
    default: break;
  }
  l10_cmd = 0;

  BswStack_MainFunction();             /* EthIf Rx/Tx/State, TcpIp (lwIP timer), Eth, EthTrcv */

  if (HAL_GetTick() - s_tickObs >= 200U)
  {
    s_tickObs = HAL_GetTick();
    L10_Observe();
  }
}
