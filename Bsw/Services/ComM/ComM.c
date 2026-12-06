/*
 * ComM.c - Communication Manager toi thieu (1 kenh Ethernet, 2 user). Bai 11.
 *
 * Trang thai kenh:
 *   NO_COM_NO_PENDING_REQUEST --co user FULL--> NO_COM_REQUEST_PENDING (goi EthSM_RequestComMode FULL)
 *   NO_COM_REQUEST_PENDING --EthSM bao FULL--> FULL_COM_NETWORK_REQUESTED
 *   FULL_COM_NETWORK_REQUESTED --khong user nao FULL--> FULL_COM_READY_SLEEP (dem NM light timeout)
 *   FULL_COM_READY_SLEEP --het timeout--> NO_COM_NO_PENDING_REQUEST (goi EthSM_RequestComMode NO)
 *   FULL_COM_* --EthSM bao NO (vi du mat link)--> NO_COM_REQUEST_PENDING (EthSM van duoc yeu cau FULL)
 */
#include "ComM.h"
#include "EthSM.h"
#include <string.h>

static const ComM_UserConfigType ComM_UserConfig[COMM_MAX_USERS] =
{
  { .Channel = ComMConf_ComMChannel_EthChannel0 },   /* Diag */
  { .Channel = ComMConf_ComMChannel_EthChannel0 },   /* App */
};
static const ComM_ChannelConfigType ComM_ChannelConfig[COMM_MAX_CHANNELS] =
{
  { .BusSmNetwork = 0U, .NmLightTimeoutMs = COMM_NM_LIGHT_TIMEOUT_MS },
};
const ComM_ConfigType ComM_Config =
{
  .User = ComM_UserConfig, .NumUsers = COMM_MAX_USERS,
  .Channel = ComM_ChannelConfig, .NumChannels = COMM_MAX_CHANNELS,
};

static const ComM_ConfigType *s_cfg = NULL_PTR;
static boolean s_init = FALSE;
static ComM_ModeType s_userReq[COMM_MAX_USERS];
static ComM_Lsn_DiagType s_ch[COMM_MAX_CHANNELS];

void ComM_Init(const ComM_ConfigType *ConfigPtr)
{
  uint8 i;

  if ((ConfigPtr == NULL_PTR) || (ConfigPtr->NumUsers > COMM_MAX_USERS) || (ConfigPtr->NumChannels > COMM_MAX_CHANNELS))
  {
    return;
  }
  s_cfg = ConfigPtr;
  for (i = 0U; i < COMM_MAX_USERS; i++) { s_userReq[i] = COMM_NO_COMMUNICATION; }
  memset(s_ch, 0, sizeof(s_ch));
  for (i = 0U; i < COMM_MAX_CHANNELS; i++)
  {
    s_ch[i].state = COMM_NO_COM_NO_PENDING_REQUEST;
    s_ch[i].busMode = COMM_NO_COMMUNICATION;
    s_ch[i].channelRequest = COMM_NO_COMMUNICATION;
  }
  s_init = TRUE;
}

Std_ReturnType ComM_RequestComMode(ComM_UserHandleType User, ComM_ModeType ComMode)
{
  if ((s_init != TRUE) || (User >= s_cfg->NumUsers) ||
      ((ComMode != COMM_NO_COMMUNICATION) && (ComMode != COMM_FULL_COMMUNICATION)))
  {
    return E_NOT_OK;                                  /* ban nay khong ho tro SILENT */
  }
  s_userReq[User] = ComMode;                          /* chi ghi nhan; ComM_MainFunction_0 xu ly */
  return E_OK;
}

Std_ReturnType ComM_GetRequestedComMode(ComM_UserHandleType User, ComM_ModeType *ComMode)
{
  if ((s_init != TRUE) || (User >= s_cfg->NumUsers) || (ComMode == NULL_PTR)) { return E_NOT_OK; }
  *ComMode = s_userReq[User];
  return E_OK;
}

Std_ReturnType ComM_GetCurrentComMode(ComM_UserHandleType User, ComM_ModeType *ComMode)
{
  if ((s_init != TRUE) || (User >= s_cfg->NumUsers) || (ComMode == NULL_PTR)) { return E_NOT_OK; }
  *ComMode = s_ch[s_cfg->User[User].Channel].busMode;
  return E_OK;
}

Std_ReturnType ComM_GetState(NetworkHandleType Channel, ComM_StateType *State)
{
  if ((s_init != TRUE) || (Channel >= s_cfg->NumChannels) || (State == NULL_PTR)) { return E_NOT_OK; }
  *State = s_ch[Channel].state;
  return E_OK;
}

void ComM_BusSM_ModeIndication(NetworkHandleType Channel, ComM_ModeType *ComMode)
{
  if ((s_init != TRUE) || (Channel >= s_cfg->NumChannels) || (ComMode == NULL_PTR)) { return; }
  s_ch[Channel].busMode = *ComMode;
  s_ch[Channel].indications++;
}

static void ComM_RequestBusSm(NetworkHandleType ch, ComM_ModeType mode)
{
  (void)EthSM_RequestComMode(s_cfg->Channel[ch].BusSmNetwork, mode);
  s_ch[ch].busSmRequests++;
}

static void ComM_ChannelMain(NetworkHandleType ch)
{
  ComM_Lsn_DiagType *c = &s_ch[ch];
  uint8 u;

  /* Phan xu: FULL neu co it nhat 1 user cua kenh yeu cau FULL */
  c->channelRequest = COMM_NO_COMMUNICATION;
  for (u = 0U; u < s_cfg->NumUsers; u++)
  {
    if ((s_cfg->User[u].Channel == ch) && (s_userReq[u] == COMM_FULL_COMMUNICATION))
    {
      c->channelRequest = COMM_FULL_COMMUNICATION;
    }
  }

  switch (c->state)
  {
    case COMM_NO_COM_NO_PENDING_REQUEST:
      if (c->channelRequest == COMM_FULL_COMMUNICATION)
      {
        ComM_RequestBusSm(ch, COMM_FULL_COMMUNICATION);
        c->state = COMM_NO_COM_REQUEST_PENDING;
      }
      break;
    case COMM_NO_COM_REQUEST_PENDING:
      if (c->channelRequest == COMM_NO_COMMUNICATION)
      {
        ComM_RequestBusSm(ch, COMM_NO_COMMUNICATION);
        c->state = COMM_NO_COM_NO_PENDING_REQUEST;
      }
      else if (c->busMode == COMM_FULL_COMMUNICATION)
      {
        c->state = COMM_FULL_COM_NETWORK_REQUESTED;
      }
      else
      {
        /* cho EthSM: link, DHCP... */
      }
      break;
    case COMM_FULL_COM_NETWORK_REQUESTED:
      if (c->busMode != COMM_FULL_COMMUNICATION)
      {
        c->state = COMM_NO_COM_REQUEST_PENDING;       /* mat mang ngoai y muon; EthSM tu phuc hoi */
      }
      else if (c->channelRequest == COMM_NO_COMMUNICATION)
      {
        c->readySleepLeftMs = s_cfg->Channel[ch].NmLightTimeoutMs;
        c->state = COMM_FULL_COM_READY_SLEEP;
      }
      else
      {
        /* giu FULL */
      }
      break;
    case COMM_FULL_COM_READY_SLEEP:
      if (c->channelRequest == COMM_FULL_COMMUNICATION)
      {
        c->state = (c->busMode == COMM_FULL_COMMUNICATION) ? COMM_FULL_COM_NETWORK_REQUESTED : COMM_NO_COM_REQUEST_PENDING;
      }
      else if ((c->busMode != COMM_FULL_COMMUNICATION) || (c->readySleepLeftMs <= COMM_MAIN_FUNCTION_PERIOD_MS))
      {
        c->readySleepLeftMs = 0U;
        ComM_RequestBusSm(ch, COMM_NO_COMMUNICATION);
        c->state = COMM_NO_COM_NO_PENDING_REQUEST;
      }
      else
      {
        c->readySleepLeftMs -= COMM_MAIN_FUNCTION_PERIOD_MS;
      }
      break;
    default:
      c->state = COMM_NO_COM_NO_PENDING_REQUEST;
      break;
  }
}

void ComM_MainFunction_0(void)
{
  if (s_init != TRUE) { return; }
  ComM_ChannelMain(ComMConf_ComMChannel_EthChannel0);
}

const ComM_Lsn_DiagType *ComM_Lsn_GetDiag(NetworkHandleType Channel)
{
  if (Channel >= COMM_MAX_CHANNELS) { return NULL_PTR; }
  return &s_ch[Channel];
}
