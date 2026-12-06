/*
 * ComM_Types.h - Kieu du lieu ComM dung chung voi cac Bus State Manager (EthSM...). Bai 11.
 * Ten theo SWS ComM R4.x. Gia tri COMM_NO/SILENT/FULL_COMMUNICATION theo thu tu SWS (0, 1, 2).
 */
#ifndef COMM_TYPES_H
#define COMM_TYPES_H

#include "ComStack_Types.h"

typedef uint8 ComM_ModeType;
#define COMM_NO_COMMUNICATION      ((ComM_ModeType)0U)
#define COMM_SILENT_COMMUNICATION  ((ComM_ModeType)1U)
#define COMM_FULL_COMMUNICATION    ((ComM_ModeType)2U)

/* Nguoi dung ComM (ung dung, SWC...). Chi so tinh */
typedef uint8 ComM_UserHandleType;

/* Trang thai con cua mot kenh ComM (rut gon: khong co SILENT) */
typedef enum
{
  COMM_NO_COM_NO_PENDING_REQUEST = 0,
  COMM_NO_COM_REQUEST_PENDING    = 1,
  COMM_FULL_COM_NETWORK_REQUESTED = 2,
  COMM_FULL_COM_READY_SLEEP      = 3,
  COMM_SILENT_COM                = 4
} ComM_StateType;

/* Ma tra ve them cua ComM_RequestComMode (SWS: COMM_E_MODE_LIMITATION) */
#define COMM_E_MODE_LIMITATION     ((Std_ReturnType)2U)

#endif /* COMM_TYPES_H */
