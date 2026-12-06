/*
 * ComM.h - Communication Manager, ban toi thieu. Bai 11: docs/lesson11-ethsm-comm.html
 *
 * Theo AUTOSAR R4.x SWS ComM, rut gon manh:
 *   - 1 kenh (channel 0, Ethernet, Bus SM = EthSM), 2 user.
 *   - Phan xu: kenh can FULL neu CO IT NHAT MOT user yeu cau FULL.
 *   - Khong NM day du: kieu "NM light": khi khong con user nao can FULL, kenh o
 *     FULL_COM_READY_SLEEP them COMM_NM_LIGHT_TIMEOUT_MS roi moi yeu cau EthSM NO_COMMUNICATION.
 *   - Khong co: SILENT, inhibition / mode limitation, wakeup, partial network, BswM, Dcm.
 *   - Coi nhu EcuM da cho phep giao tiep (ComM_CommunicationAllowed = TRUE).
 *
 * Phu thuoc: ComM.c -> EthSM.h
 */
#ifndef COMM_H
#define COMM_H

#include "ComM_Types.h"
#include "ComM_BusSm.h"

/* ---------- Cau hinh (thay cho ComM_Cfg) ---------- */
#define COMM_MAX_CHANNELS            1U
#define COMM_MAX_USERS               2U
#define ComMConf_ComMChannel_EthChannel0   0U
#define ComMConf_ComMUser_Diag       0U     /* vi du: "can mang de chan doan" */
#define ComMConf_ComMUser_App        1U     /* vi du: ung dung (bai 12: SoAd/PduR) */
#define COMM_MAIN_FUNCTION_PERIOD_MS 10U    /* BswStack goi ComM_MainFunction_0 moi 10 ms */
#define COMM_NM_LIGHT_TIMEOUT_MS     3000U  /* thoi gian o READY_SLEEP truoc khi tat mang */

typedef struct
{
  NetworkHandleType Channel;     /* kenh ComM cua user (ComMUserChannel) */
} ComM_UserConfigType;

typedef struct
{
  NetworkHandleType BusSmNetwork;   /* network cua EthSM ung voi kenh nay */
  uint32            NmLightTimeoutMs;
} ComM_ChannelConfigType;

typedef struct
{
  const ComM_UserConfigType    *User;
  uint8                         NumUsers;
  const ComM_ChannelConfigType *Channel;
  uint8                         NumChannels;
} ComM_ConfigType;

extern const ComM_ConfigType ComM_Config;

/* ================= API chuan ================= */
void           ComM_Init(const ComM_ConfigType *ConfigPtr);
Std_ReturnType ComM_RequestComMode(ComM_UserHandleType User, ComM_ModeType ComMode);
Std_ReturnType ComM_GetRequestedComMode(ComM_UserHandleType User, ComM_ModeType *ComMode);
/* Che do hien tai cua kenh ma user dung (theo bao cao cua Bus SM) */
Std_ReturnType ComM_GetCurrentComMode(ComM_UserHandleType User, ComM_ModeType *ComMode);
Std_ReturnType ComM_GetState(NetworkHandleType Channel, ComM_StateType *State);
/* SWS: moi kenh co 1 ham ComM_MainFunction_<ChannelId>. Kenh 0: */
void           ComM_MainFunction_0(void);

/* ================= Rieng cho bai hoc ================= */
typedef struct
{
  ComM_StateType state;
  ComM_ModeType  busMode;          /* che do EthSM bao gan nhat */
  ComM_ModeType  channelRequest;   /* ket qua phan xu: FULL neu co user can */
  uint32         readySleepLeftMs; /* thoi gian con lai o READY_SLEEP */
  uint32         busSmRequests;    /* so lan goi EthSM_RequestComMode */
  uint32         indications;      /* so lan ComM_BusSM_ModeIndication */
} ComM_Lsn_DiagType;

const ComM_Lsn_DiagType *ComM_Lsn_GetDiag(NetworkHandleType Channel);

#endif /* COMM_H */
