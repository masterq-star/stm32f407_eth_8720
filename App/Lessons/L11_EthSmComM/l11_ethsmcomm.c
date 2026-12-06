/*
 * l11_ethsmcomm.c - Bai 11: ComM -> EthSM -> EthIf / TcpIp. Mang chi bat khi co user can.
 * Ly thuyet: docs/lesson11-ethsm-comm.html, muc 9 la bai tap.
 *
 * L11_Init gianh khoi ETH (giong bai 10) va dung chong Bsw muc ETHSM:
 *   BswStack_Init(ETHSM) = Eth, EthTrcv, EthIf, TcpIp, EthSM, ComM.
 * Khac bai 10: KHONG co link hook, KHONG tu bat controller. Luc dau khong user nao yeu cau, nen
 * EthSM o OFFLINE va ping KHONG tra loi. Ghi l11_cmd = 1 (user Diag xin FULL_COMMUNICATION) de
 * thay chuoi: ComM -> EthSM_RequestComMode -> EthIf_SetControllerMode -> link -> TcpIp ONLINE -> ComM.
 *
 * Bien xem trong Live Expressions:
 *   l11_ethsm_state  : 0 OFFLINE, 1 WAIT_TRCVLINK, 2 WAIT_ONLINE, 3 ONLINE, 4 ONHOLD, 5 WAIT_OFFLINE
 *   l11_comm_state   : 0 NO_COM_NO_PENDING_REQUEST, 1 NO_COM_REQUEST_PENDING,
 *                      2 FULL_COM_NETWORK_REQUESTED, 3 FULL_COM_READY_SLEEP
 *   l11_comm_mode    : che do kenh EthSM bao cho ComM (0 = NO, 2 = FULL)
 *   l11_req_diag, l11_req_app : yeu cau cua 2 user (0 = NO, 2 = FULL)
 *   l11_ready_sleep_ms : thoi gian con lai o READY_SLEEP truoc khi tat mang
 *   l11_link, l11_ctrl_mode : link EthIf bao / che do EthIfCtrl (0 DOWN, 1 ACTIVE)
 *   l11_tcpip_state  : 0 ONLINE, 1 ONHOLD, 2 OFFLINE, 3 STARTUP
 *   l11_ip[4]        : dia chi IP (0.0.0.0 khi OFFLINE vi da tra DHCP)
 *   l11_transitions, l11_last_from, l11_last_to, l11_last_event : phep chuyen EthSM gan nhat
 *                      (event: 1 REQ_FULL, 2 REQ_NO, 3 LINK_UP, 4 LINK_DOWN, 5 TCPIP_ONLINE,
 *                       6 TCPIP_OFFLINE, 7 TCPIP_OTHER)
 *   l11_link_lost    : so lan ONLINE -> ONHOLD (rut cap)
 *   l11_t_online_ms  : thoi gian tu luc ComM co yeu cau FULL toi khi EthSM ONLINE
 *   l11_ping_seen    : so ICMP echo request toi 192.168.0.110 ma Eth nhan duoc
 *                      (dem ca khi TcpIp chua ONLINE; controller DOWN thi khong nhan gi)
 *   l11_model_ok, l11_model_bad : bai 11.4 - L11_NextState so voi EthSM (moi phep chuyen that)
 *   l11_table_ok, l11_table_bad : bai 11.4 - lenh 5: so ca bang 6 trang thai x 7 su kien
 *
 * l11_cmd (ghi so, tu ve 0 khi xong):
 *   1 = user Diag: FULL_COMMUNICATION     2 = user Diag: NO_COMMUNICATION
 *   3 = user App : FULL_COMMUNICATION     4 = user App : NO_COMMUNICATION
 *   5 = chay tu kiem tra bang chuyen trang thai (bai 11.4)
 *   6 = "rut cap mem": EthTrcv_StartAutoNegotiation -> link rot ~2 s roi len lai
 *   9 = xoa bo dem
 */
#include "l11_ethsmcomm.h"
#include "app_main.h"
#include "main.h"
#include "BswStack.h"
#include "EthIf.h"
#include "EthTrcv.h"
#include "TcpIp.h"
#include "EthSM.h"
#include "ComM.h"

#define L11_NET    0U
#define L11_CTRL   EthIfConf_EthIfController_EthIfCtrl0

extern ETH_HandleTypeDef heth;

volatile uint32_t l11_ethsm_state = 0, l11_comm_state = 0, l11_comm_mode = 0;
volatile uint32_t l11_req_diag = 0, l11_req_app = 0, l11_ready_sleep_ms = 0;
volatile uint32_t l11_link = 0, l11_ctrl_mode = 0, l11_tcpip_state = 2;
volatile uint8_t  l11_ip[4];
volatile uint32_t l11_transitions = 0, l11_last_from = 0, l11_last_to = 0, l11_last_event = 0;
volatile uint32_t l11_link_lost = 0, l11_t_online_ms = 0, l11_ping_seen = 0;
volatile uint32_t l11_model_ok = 0, l11_model_bad = 0, l11_table_ok = 0, l11_table_bad = 0;
volatile uint32_t l11_cmd = 0;

static uint32_t s_tickObs = 0U, s_seenTransitions = 0U;
static uint32_t s_tReq = 0U;   /* 0 = khong do */

/* ===================== BAI 11.4: bang chuyen trang thai EthSM ===================== */

/* Tra trang thai ke tiep cua EthSM khi gap su kien ev o trang thai st (khong doi -> tra st).
 * Cac trang thai khac da viet san. Ban viet case ETHSM_STATE_ONLINE:
 *   - ComM yeu cau NO_COMMUNICATION  -> ?
 *   - link xuong                     -> ?
 *   - TcpIp bao khong con ONLINE (ETHSM_EV_TCPIP_OTHER hoac ETHSM_EV_TCPIP_OFFLINE) -> ?
 * Xem so do o muc 4 cua docs. */
static EthSM_NetworkModeStateType L11_NextState(EthSM_NetworkModeStateType st, EthSM_Lsn_EventType ev)
{
  switch (st)
  {
    case ETHSM_STATE_OFFLINE:
      if (ev == ETHSM_EV_REQ_FULL) return ETHSM_STATE_WAIT_TRCVLINK;
      break;
    case ETHSM_STATE_WAIT_TRCVLINK:
      if (ev == ETHSM_EV_REQ_NO) return ETHSM_STATE_OFFLINE;
      if (ev == ETHSM_EV_LINK_UP) return ETHSM_STATE_WAIT_ONLINE;
      break;
    case ETHSM_STATE_WAIT_ONLINE:
      if (ev == ETHSM_EV_REQ_NO) return ETHSM_STATE_WAIT_OFFLINE;
      if (ev == ETHSM_EV_LINK_DOWN) return ETHSM_STATE_WAIT_TRCVLINK;
      if (ev == ETHSM_EV_TCPIP_ONLINE) return ETHSM_STATE_ONLINE;
      break;
    case ETHSM_STATE_ONLINE:
      /* TODO */
      break;
    case ETHSM_STATE_ONHOLD:
      if (ev == ETHSM_EV_REQ_NO) return ETHSM_STATE_WAIT_OFFLINE;
      if (ev == ETHSM_EV_LINK_UP) return ETHSM_STATE_WAIT_ONLINE;
      break;
    case ETHSM_STATE_WAIT_OFFLINE:
      if (ev == ETHSM_EV_TCPIP_OFFLINE) return ETHSM_STATE_OFFLINE;
      break;
    default:
      break;
  }
  return st;
}

/* ============================================================================================== */

static void L11_TableSelfTest(void)
{
  int s, e;
  l11_table_ok = l11_table_bad = 0;
  for (s = ETHSM_STATE_OFFLINE; s <= ETHSM_STATE_WAIT_OFFLINE; s++)
  {
    for (e = ETHSM_EV_REQ_FULL; e <= ETHSM_EV_TCPIP_OTHER; e++)
    {
      if (L11_NextState((EthSM_NetworkModeStateType)s, (EthSM_Lsn_EventType)e) ==
          EthSM_Lsn_NextState((EthSM_NetworkModeStateType)s, (EthSM_Lsn_EventType)e)) l11_table_ok++;
      else l11_table_bad++;
    }
  }
}

/* Dem ping toi board: IPv4 (proto 1) ICMP type 8, IP dich = IP cua board. Chi doc, khong sua frame */
static void L11_RxHook(uint8 CtrlIdx, Eth_FrameType FrameType, boolean IsBroadcast,
                       const uint8 *PhysAddrPtr, const Eth_DataType *DataPtr, uint16 LenByte)
{
  (void)CtrlIdx; (void)IsBroadcast; (void)PhysAddrPtr;
  if (FrameType == 0x0800U && LenByte >= 28U && DataPtr[9] == 1U)
  {
    uint32_t ihl = (uint32_t)(DataPtr[0] & 0x0FU) * 4U;
    if (ihl + 8U <= LenByte && DataPtr[ihl] == 8U &&
        DataPtr[16] == 192U && DataPtr[17] == 168U && DataPtr[18] == 0U && DataPtr[19] == 110U)
    {
      l11_ping_seen++;
    }
  }
}

static void L11_UserRequest(ComM_UserHandleType user, ComM_ModeType mode)
{
  if (ComM_RequestComMode(user, mode) == E_OK && mode == COMM_FULL_COMMUNICATION &&
      l11_ethsm_state != ETHSM_STATE_ONLINE && s_tReq == 0U)
  {
    s_tReq = HAL_GetTick();
  }
}

static void L11_Observe(void)
{
  const EthSM_Lsn_DiagType *sd = EthSM_Lsn_GetDiag(L11_NET);
  const ComM_Lsn_DiagType *cd = ComM_Lsn_GetDiag(ComMConf_ComMChannel_EthChannel0);
  const EthIf_Lsn_StatsType *es = EthIf_Lsn_GetStats();
  const TcpIp_Lsn_DiagType *td = TcpIp_Lsn_GetDiag();
  EthSM_NetworkModeStateType st = ETHSM_STATE_OFFLINE;
  ComM_ModeType m = COMM_NO_COMMUNICATION;
  uint32_t ip = td->ipAddr;

  (void)EthSM_GetCurrentInternalMode(L11_NET, &st);
  l11_ethsm_state = (uint32_t)st;
  l11_comm_state = (uint32_t)cd->state;
  l11_comm_mode = (uint32_t)cd->busMode;
  l11_ready_sleep_ms = cd->readySleepLeftMs;
  if (ComM_GetRequestedComMode(ComMConf_ComMUser_Diag, &m) == E_OK) l11_req_diag = m;
  if (ComM_GetRequestedComMode(ComMConf_ComMUser_App, &m) == E_OK) l11_req_app = m;
  l11_link = es->linkState[L11_CTRL];
  l11_ctrl_mode = es->ctrlMode[L11_CTRL];
  l11_tcpip_state = (uint32_t)td->state;
  l11_ip[0] = (uint8_t)(ip & 0xFFU);
  l11_ip[1] = (uint8_t)((ip >> 8) & 0xFFU);
  l11_ip[2] = (uint8_t)((ip >> 16) & 0xFFU);
  l11_ip[3] = (uint8_t)((ip >> 24) & 0xFFU);
  l11_link_lost = sd->linkLost;

  /* Moi phep chuyen moi cua EthSM: kiem tra ham cua ban co du doan dung khong */
  if (sd->transitions != s_seenTransitions)
  {
    s_seenTransitions = sd->transitions;
    l11_transitions = sd->transitions;
    l11_last_from = (uint32_t)sd->lastFrom;
    l11_last_to = (uint32_t)sd->lastTo;
    l11_last_event = (uint32_t)sd->lastEvent;
    if (L11_NextState(sd->lastFrom, sd->lastEvent) == sd->lastTo) l11_model_ok++;
    else l11_model_bad++;
  }
  if (st == ETHSM_STATE_ONLINE && s_tReq != 0U)
  {
    l11_t_online_ms = HAL_GetTick() - s_tReq;
    s_tReq = 0U;
  }
}

void L11_Init(void)
{
  App_SetNetworkStackRunning(false);
  (void)HAL_ETH_Stop(&heth);

  BswStack_Init(BSWSTACK_LEVEL_ETHSM);
  EthIf_SetTestHooks(L11_RxHook, NULL_PTR);
  EthIf_SetLinkHook(NULL_PTR);         /* EthSM nhan link qua EthSM_TrcvLinkStateChg */
  /* Khong yeu cau gi: mang o OFFLINE cho toi khi user xin FULL (l11_cmd = 1 hoac 3) */
  s_tickObs = HAL_GetTick();
  L11_Observe();
}

void L11_MainFunction(void)
{
  switch (l11_cmd)
  {
    case 1: L11_UserRequest(ComMConf_ComMUser_Diag, COMM_FULL_COMMUNICATION); break;
    case 2: L11_UserRequest(ComMConf_ComMUser_Diag, COMM_NO_COMMUNICATION); break;
    case 3: L11_UserRequest(ComMConf_ComMUser_App, COMM_FULL_COMMUNICATION); break;
    case 4: L11_UserRequest(ComMConf_ComMUser_App, COMM_NO_COMMUNICATION); break;
    case 5: L11_TableSelfTest(); break;
    case 6: (void)EthTrcv_StartAutoNegotiation(EthTrcvConf_EthTrcvConfig_EthTrcv0); break;
    case 9:
      l11_model_ok = l11_model_bad = l11_table_ok = l11_table_bad = 0;
      l11_ping_seen = 0; l11_t_online_ms = 0;
      break;
    default: break;
  }
  l11_cmd = 0;

  BswStack_MainFunction();             /* + EthSM_MainFunction, ComM_MainFunction_0 moi 10 ms */

  if (HAL_GetTick() - s_tickObs >= 50U)
  {
    s_tickObs = HAL_GetTick();
    L11_Observe();
  }
}
