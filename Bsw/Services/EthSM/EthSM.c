/*
 * EthSM.c - Ethernet State Manager (rut gon). Bai 11: docs/lesson11-ethsm-comm.html
 *
 * Moi network giu 3 "muc" dau vao (level, khong phai canh):
 *   requested : ComM dang muon FULL hay NO
 *   link      : EthIf bao link ACTIVE / DOWN
 *   tcpip     : trang thai TcpIp bao gan nhat (hoac "dang cho" sau khi EthSM vua yeu cau)
 * EthSM_MainFunction rut ra su kien phu hop voi trang thai hien tai, dung bang EthSM_Lsn_NextState
 * de biet trang thai ke tiep, roi thuc hien hanh dong cua phep chuyen (goi EthIf / TcpIp / ComM).
 * Dung muc thay vi canh giup khong mat su kien (vi du link len truoc khi EthSM toi WAIT_TRCVLINK).
 */
#include "EthSM.h"
#include "EthIf.h"
#include "TcpIp.h"
#include "ComM_BusSm.h"
#include <string.h>

/* Gia tri "dang cho TcpIp tra loi": dung SHUTDOWN vi TcpIp khong bao trang thai nay len EthSM */
#define ETHSM_TCPIP_PENDING   TCPIP_STATE_SHUTDOWN

typedef struct
{
  EthSM_NetworkModeStateType state;
  ComM_ModeType              requested;
  EthTrcv_LinkStateType      link;
  TcpIp_StateType            tcpip;
  ComM_ModeType              indicated;   /* che do da bao ComM */
} EthSM_NetType;

static const EthSM_ConfigType *s_cfg = NULL_PTR;
static boolean s_init = FALSE;
static EthSM_NetType s_net[ETHSM_MAX_NETWORKS];
static EthSM_Lsn_DiagType s_diag[ETHSM_MAX_NETWORKS];

/* ---------------- Cau hinh: 1 network = kenh ComM 0 = EthIfCtrl 0 ---------------- */
static const EthSM_NetworkConfigType EthSM_NetworkConfig[ETHSM_MAX_NETWORKS] =
{
  { .ComMChannel = 0U, .EthIfCtrlIdx = 0U },
};
const EthSM_ConfigType EthSM_Config = { .Network = EthSM_NetworkConfig, .NumNetworks = ETHSM_MAX_NETWORKS };

/* ------------------------------------------------------------------ */

EthSM_NetworkModeStateType EthSM_Lsn_NextState(EthSM_NetworkModeStateType State, EthSM_Lsn_EventType Event)
{
  switch (State)
  {
    case ETHSM_STATE_OFFLINE:
      if (Event == ETHSM_EV_REQ_FULL) { return ETHSM_STATE_WAIT_TRCVLINK; }
      break;
    case ETHSM_STATE_WAIT_TRCVLINK:
      if (Event == ETHSM_EV_REQ_NO)  { return ETHSM_STATE_OFFLINE; }
      if (Event == ETHSM_EV_LINK_UP) { return ETHSM_STATE_WAIT_ONLINE; }
      break;
    case ETHSM_STATE_WAIT_ONLINE:
      if (Event == ETHSM_EV_REQ_NO)       { return ETHSM_STATE_WAIT_OFFLINE; }
      if (Event == ETHSM_EV_LINK_DOWN)    { return ETHSM_STATE_WAIT_TRCVLINK; }
      if (Event == ETHSM_EV_TCPIP_ONLINE) { return ETHSM_STATE_ONLINE; }
      break;
    case ETHSM_STATE_ONLINE:
      if (Event == ETHSM_EV_REQ_NO)    { return ETHSM_STATE_WAIT_OFFLINE; }
      if (Event == ETHSM_EV_LINK_DOWN) { return ETHSM_STATE_ONHOLD; }
      if ((Event == ETHSM_EV_TCPIP_OTHER) || (Event == ETHSM_EV_TCPIP_OFFLINE)) { return ETHSM_STATE_WAIT_ONLINE; }
      break;
    case ETHSM_STATE_ONHOLD:
      if (Event == ETHSM_EV_REQ_NO)  { return ETHSM_STATE_WAIT_OFFLINE; }
      if (Event == ETHSM_EV_LINK_UP) { return ETHSM_STATE_WAIT_ONLINE; }
      break;
    case ETHSM_STATE_WAIT_OFFLINE:
      if (Event == ETHSM_EV_TCPIP_OFFLINE) { return ETHSM_STATE_OFFLINE; }
      break;
    default:
      break;
  }
  return State;
}

/* Rut ra 1 su kien co y nghia voi trang thai hien tai. Uu tien: yeu cau ComM > link > TcpIp */
static EthSM_Lsn_EventType EthSM_PickEvent(const EthSM_NetType *n)
{
  boolean wantFull = (n->requested == COMM_FULL_COMMUNICATION) ? TRUE : FALSE;
  boolean linkUp   = (n->link == ETHTRCV_LINK_STATE_ACTIVE) ? TRUE : FALSE;

  switch (n->state)
  {
    case ETHSM_STATE_OFFLINE:
      return wantFull ? ETHSM_EV_REQ_FULL : ETHSM_EV_NONE;
    case ETHSM_STATE_WAIT_TRCVLINK:
      if (!wantFull) { return ETHSM_EV_REQ_NO; }
      return linkUp ? ETHSM_EV_LINK_UP : ETHSM_EV_NONE;
    case ETHSM_STATE_WAIT_ONLINE:
      if (!wantFull) { return ETHSM_EV_REQ_NO; }
      if (!linkUp)   { return ETHSM_EV_LINK_DOWN; }
      return (n->tcpip == TCPIP_STATE_ONLINE) ? ETHSM_EV_TCPIP_ONLINE : ETHSM_EV_NONE;
    case ETHSM_STATE_ONLINE:
      if (!wantFull) { return ETHSM_EV_REQ_NO; }
      if (!linkUp)   { return ETHSM_EV_LINK_DOWN; }
      if (n->tcpip == TCPIP_STATE_OFFLINE) { return ETHSM_EV_TCPIP_OFFLINE; }
      if ((n->tcpip != TCPIP_STATE_ONLINE) && (n->tcpip != ETHSM_TCPIP_PENDING)) { return ETHSM_EV_TCPIP_OTHER; }
      return ETHSM_EV_NONE;
    case ETHSM_STATE_ONHOLD:
      if (!wantFull) { return ETHSM_EV_REQ_NO; }
      return linkUp ? ETHSM_EV_LINK_UP : ETHSM_EV_NONE;
    case ETHSM_STATE_WAIT_OFFLINE:
      return (n->tcpip == TCPIP_STATE_OFFLINE) ? ETHSM_EV_TCPIP_OFFLINE : ETHSM_EV_NONE;
    default:
      return ETHSM_EV_NONE;
  }
}

static void EthSM_IndicateComM(uint8 net, ComM_ModeType mode)
{
  EthSM_NetType *n = &s_net[net];
  if (n->indicated != mode)
  {
    n->indicated = mode;
    ComM_BusSM_ModeIndication(s_cfg->Network[net].ComMChannel, &mode);
  }
}

static void EthSM_RequestTcpIp(uint8 net, TcpIp_StateType st)
{
  s_net[net].tcpip = ETHSM_TCPIP_PENDING;             /* bo qua trang thai cu, cho TcpIp bao lai */
  (void)TcpIp_RequestComMode(s_cfg->Network[net].EthIfCtrlIdx, st);
}

/* Hanh dong cua phep chuyen from -> to. Tra FALSE neu khong lam duoc (giu trang thai cu) */
static boolean EthSM_DoTransition(uint8 net, EthSM_NetworkModeStateType from, EthSM_NetworkModeStateType to)
{
  uint8 ctrl = s_cfg->Network[net].EthIfCtrlIdx;

  switch (to)
  {
    case ETHSM_STATE_WAIT_TRCVLINK:
      if (from == ETHSM_STATE_OFFLINE)
      {
        /* Bat transceiver + controller. Link se len sau ~2 s (auto-negotiation) */
        if (EthIf_SetControllerMode(ctrl, ETH_MODE_ACTIVE) != E_OK) { return FALSE; }
      }
      else
      {
        EthSM_RequestTcpIp(net, TCPIP_STATE_ONHOLD);  /* WAIT_ONLINE mat link */
      }
      break;
    case ETHSM_STATE_WAIT_ONLINE:
      if ((from == ETHSM_STATE_WAIT_TRCVLINK) || (from == ETHSM_STATE_ONHOLD))
      {
        EthSM_RequestTcpIp(net, TCPIP_STATE_ONLINE);  /* TcpIp xin IP (DHCP) roi bao ONLINE */
      }
      else
      {
        EthSM_IndicateComM(net, COMM_NO_COMMUNICATION);   /* ONLINE nhung TcpIp mat IP */
      }
      break;
    case ETHSM_STATE_ONLINE:
      EthSM_IndicateComM(net, COMM_FULL_COMMUNICATION);
      break;
    case ETHSM_STATE_ONHOLD:
      EthSM_RequestTcpIp(net, TCPIP_STATE_ONHOLD);
      EthSM_IndicateComM(net, COMM_NO_COMMUNICATION);
      s_diag[net].linkLost++;
      break;
    case ETHSM_STATE_WAIT_OFFLINE:
      EthSM_RequestTcpIp(net, TCPIP_STATE_OFFLINE);   /* TcpIp tra IP, dong socket, bao OFFLINE */
      break;
    case ETHSM_STATE_OFFLINE:
      if (from == ETHSM_STATE_WAIT_TRCVLINK)
      {
        /* chua tung ONLINE (hoac dang ONHOLD vi mat link): bao TcpIp OFFLINE, khong can cho */
        EthSM_RequestTcpIp(net, TCPIP_STATE_OFFLINE);
      }
      (void)EthIf_SetControllerMode(ctrl, ETH_MODE_DOWN);
      EthSM_IndicateComM(net, COMM_NO_COMMUNICATION);
      break;
    default:
      break;
  }
  return TRUE;
}

/* ------------------------------------------------------------------ */

void EthSM_Init(const EthSM_ConfigType *ConfigPtr)
{
  uint8 i;

  if ((ConfigPtr == NULL_PTR) || (ConfigPtr->NumNetworks == 0U) || (ConfigPtr->NumNetworks > ETHSM_MAX_NETWORKS))
  {
    return;
  }
  s_cfg = ConfigPtr;
  for (i = 0U; i < ETHSM_MAX_NETWORKS; i++)
  {
    s_net[i].state     = ETHSM_STATE_OFFLINE;
    s_net[i].requested = COMM_NO_COMMUNICATION;
    s_net[i].link      = ETHTRCV_LINK_STATE_DOWN;
    s_net[i].tcpip     = TCPIP_STATE_OFFLINE;
    s_net[i].indicated = COMM_NO_COMMUNICATION;
  }
  memset(s_diag, 0, sizeof(s_diag));
  s_init = TRUE;
}

Std_ReturnType EthSM_RequestComMode(NetworkHandleType NetworkHandle, ComM_ModeType ComM_Mode)
{
  if ((s_init != TRUE) || (NetworkHandle >= s_cfg->NumNetworks) ||
      ((ComM_Mode != COMM_NO_COMMUNICATION) && (ComM_Mode != COMM_FULL_COMMUNICATION)))
  {
    return E_NOT_OK;                                  /* SILENT khong co tren Ethernet */
  }
  s_net[NetworkHandle].requested = ComM_Mode;
  s_diag[NetworkHandle].requested = ComM_Mode;
  return E_OK;
}

Std_ReturnType EthSM_GetCurrentComMode(NetworkHandleType NetworkHandle, ComM_ModeType *ComM_ModePtr)
{
  if ((s_init != TRUE) || (NetworkHandle >= s_cfg->NumNetworks) || (ComM_ModePtr == NULL_PTR))
  {
    return E_NOT_OK;
  }
  *ComM_ModePtr = (s_net[NetworkHandle].state == ETHSM_STATE_ONLINE) ? COMM_FULL_COMMUNICATION : COMM_NO_COMMUNICATION;
  return E_OK;
}

Std_ReturnType EthSM_GetCurrentInternalMode(NetworkHandleType NetworkHandle, EthSM_NetworkModeStateType *EthSM_InternalMode)
{
  if ((s_init != TRUE) || (NetworkHandle >= s_cfg->NumNetworks) || (EthSM_InternalMode == NULL_PTR))
  {
    return E_NOT_OK;
  }
  *EthSM_InternalMode = s_net[NetworkHandle].state;
  return E_OK;
}

static sint16 EthSM_NetOfCtrl(uint8 CtrlIdx)
{
  uint8 i;
  for (i = 0U; i < s_cfg->NumNetworks; i++)
  {
    if (s_cfg->Network[i].EthIfCtrlIdx == CtrlIdx) { return (sint16)i; }
  }
  return -1;
}

void EthSM_TrcvLinkStateChg(uint8 CtrlIdx, EthTrcv_LinkStateType TransceiverLinkState)
{
  sint16 n;
  if (s_init != TRUE) { return; }                    /* bai 10: EthSM chua chay */
  n = EthSM_NetOfCtrl(CtrlIdx);
  if (n < 0) { return; }
  s_net[n].link = TransceiverLinkState;
  s_diag[n].link = TransceiverLinkState;
}

void EthSM_TcpIpModeIndication(uint8 CtrlIdx, TcpIp_StateType TcpIpState)
{
  sint16 n;
  if (s_init != TRUE) { return; }
  n = EthSM_NetOfCtrl(CtrlIdx);
  if (n < 0) { return; }
  s_net[n].tcpip = TcpIpState;
  s_diag[n].tcpip = TcpIpState;
}

void EthSM_MainFunction(void)
{
  uint8 i, k;

  if (s_init != TRUE) { return; }
  for (i = 0U; i < s_cfg->NumNetworks; i++)
  {
    /* Toi da 3 phep chuyen moi chu ky de trang thai "lang" nhanh ma khong lap vo han */
    for (k = 0U; k < 3U; k++)
    {
      EthSM_NetType *n = &s_net[i];
      EthSM_Lsn_EventType ev = EthSM_PickEvent(n);
      EthSM_NetworkModeStateType to;

      if (ev == ETHSM_EV_NONE) { break; }
      to = EthSM_Lsn_NextState(n->state, ev);
      if (to == n->state) { break; }
      if (EthSM_DoTransition(i, n->state, to) != TRUE) { break; }
      s_diag[i].transitions++;
      s_diag[i].lastFrom  = n->state;
      s_diag[i].lastTo    = to;
      s_diag[i].lastEvent = ev;
      n->state = to;
    }
  }
}

const EthSM_Lsn_DiagType *EthSM_Lsn_GetDiag(NetworkHandleType NetworkHandle)
{
  if (NetworkHandle >= ETHSM_MAX_NETWORKS) { return NULL_PTR; }
  return &s_diag[NetworkHandle];
}
