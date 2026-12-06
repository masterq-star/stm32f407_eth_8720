/*
 * EthSM.h - Ethernet State Manager. Bai 11: docs/lesson11-ethsm-comm.html
 *
 * Theo AUTOSAR R4.x SWS EthSM (rut gon: 1 network, khong Dem, khong BswM, khong EthSwt).
 * EthSM la "Bus State Manager" cua Ethernet: nhan yeu cau FULL/NO_COMMUNICATION tu ComM va dieu
 * khien EthIf (controller + transceiver) va TcpIp theo dung thu tu, roi bao ket qua ve ComM.
 *
 * May trang thai (EthSM_NetworkModeStateType, ten theo SWS R4.x):
 *   OFFLINE --FULL_COM--> WAIT_TRCVLINK --link up--> WAIT_ONLINE --TcpIp ONLINE--> ONLINE
 *   ONLINE --link down--> ONHOLD --link up--> WAIT_ONLINE
 *   ONLINE/ONHOLD/WAIT_ONLINE --NO_COM--> WAIT_OFFLINE --TcpIp OFFLINE--> OFFLINE
 * Ban SWS moi hon co them trang thai con (vi du cho CtrlModeIndication); xem SWS ban ban dung.
 *
 * LECH SWS (co chu y):
 *   - EthIf_SetControllerMode dong bo nen khong cho EthSM_CtrlModeIndication.
 *   - Su kien (link, TcpIp, yeu cau) duoc chot trong callback va xu ly trong EthSM_MainFunction.
 *   - Tu ONHOLD khi link len lai: di qua WAIT_ONLINE (cho TcpIp bao ONLINE) thay vi nhay thang ONLINE.
 *
 * Phu thuoc: EthSM.c -> EthIf.h, TcpIp.h, ComM_BusSm.h
 */
#ifndef ETHSM_H
#define ETHSM_H

#include "ComM_Types.h"
#include "EthSM_Cbk.h"

typedef enum
{
  ETHSM_STATE_OFFLINE       = 0,
  ETHSM_STATE_WAIT_TRCVLINK = 1,
  ETHSM_STATE_WAIT_ONLINE   = 2,
  ETHSM_STATE_ONLINE        = 3,
  ETHSM_STATE_ONHOLD        = 4,
  ETHSM_STATE_WAIT_OFFLINE  = 5
} EthSM_NetworkModeStateType;

/* ---------- Cau hinh (thay cho EthSM_Cfg) ---------- */
#define ETHSM_MAX_NETWORKS   1U
typedef struct
{
  NetworkHandleType ComMChannel;   /* kenh ComM tuong ung (EthSMComMNetworkHandleRef) */
  uint8             EthIfCtrlIdx;  /* controller EthIf (EthSMEthIfControllerRef) */
} EthSM_NetworkConfigType;

typedef struct
{
  const EthSM_NetworkConfigType *Network;
  uint8                          NumNetworks;
} EthSM_ConfigType;

extern const EthSM_ConfigType EthSM_Config;

/* ================= API chuan ================= */
void           EthSM_Init(const EthSM_ConfigType *ConfigPtr);
Std_ReturnType EthSM_RequestComMode(NetworkHandleType NetworkHandle, ComM_ModeType ComM_Mode);
Std_ReturnType EthSM_GetCurrentComMode(NetworkHandleType NetworkHandle, ComM_ModeType *ComM_ModePtr);
Std_ReturnType EthSM_GetCurrentInternalMode(NetworkHandleType NetworkHandle, EthSM_NetworkModeStateType *EthSM_InternalMode);
void           EthSM_MainFunction(void);

/* ================= Rieng cho bai hoc ================= */
typedef enum
{
  ETHSM_EV_NONE = 0,
  ETHSM_EV_REQ_FULL,      /* ComM yeu cau FULL_COMMUNICATION */
  ETHSM_EV_REQ_NO,        /* ComM yeu cau NO_COMMUNICATION */
  ETHSM_EV_LINK_UP,
  ETHSM_EV_LINK_DOWN,
  ETHSM_EV_TCPIP_ONLINE,
  ETHSM_EV_TCPIP_OFFLINE, /* TcpIp bao OFFLINE */
  ETHSM_EV_TCPIP_OTHER    /* TcpIp bao STARTUP / ONHOLD (mat IP...) */
} EthSM_Lsn_EventType;

typedef struct
{
  uint32 transitions;                    /* tong so lan doi trang thai */
  EthSM_NetworkModeStateType lastFrom;   /* lan chuyen gan nhat */
  EthSM_NetworkModeStateType lastTo;
  EthSM_Lsn_EventType        lastEvent;
  EthTrcv_LinkStateType      link;       /* link EthIf bao gan nhat */
  TcpIp_StateType            tcpip;      /* trang thai TcpIp bao gan nhat */
  ComM_ModeType              requested;  /* che do ComM dang yeu cau */
  uint32 linkLost;                       /* so lan ONLINE -> ONHOLD */
} EthSM_Lsn_DiagType;

const EthSM_Lsn_DiagType *EthSM_Lsn_GetDiag(NetworkHandleType NetworkHandle);

/* Bang chuyen trang thai THUAN (khong goi API nao). EthSM_MainFunction dung no de quyet dinh
 * trang thai ke tiep; bai 11.4 so sanh voi ban cua nguoi hoc. */
EthSM_NetworkModeStateType EthSM_Lsn_NextState(EthSM_NetworkModeStateType State, EthSM_Lsn_EventType Event);

#endif /* ETHSM_H */
