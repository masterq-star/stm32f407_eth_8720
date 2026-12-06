/*
 * BswStack.h - Khoi tao va lap lich cac module Bsw cho bai 10-12 (KHONG phai module AUTOSAR).
 *
 * Trong ECU AUTOSAR that:
 *   - EcuM goi <Module>_Init theo danh sach cau hinh (driver truoc, service sau).
 *   - OS/RTE goi <Module>_MainFunction theo chu ky cau hinh (task 1 ms, 10 ms...).
 * Du an khong co OS: BswStack lam ca hai viec, dung HAL_GetTick de chia chu ky.
 *
 * Truoc BswStack_Init, bai hoc phai: App_SetNetworkStackRunning(false) va HAL_ETH_Stop(&heth).
 */
#ifndef BSWSTACK_H
#define BSWSTACK_H

#include "Std_Types.h"

typedef enum
{
  BSWSTACK_LEVEL_TCPIP = 1,   /* bai 10: Eth, EthTrcv, EthIf, TcpIp */
  BSWSTACK_LEVEL_ETHSM = 2,   /* bai 11: + EthSM, ComM */
  BSWSTACK_LEVEL_SOAD  = 3    /* bai 12: + SoAd, PduR */
} BswStack_LevelType;

void BswStack_Init(BswStack_LevelType Level);

/* Goi moi vong lap chinh:
 *   moi lan : EthIf_MainFunctionRx, EthIf_MainFunctionTx
 *   10 ms   : TcpIp_MainFunction, EthSM_MainFunction, ComM_MainFunction_0, SoAd_MainFunction, Eth_MainFunction
 *   100 ms  : EthIf_MainFunctionState, EthTrcv_MainFunction */
void BswStack_MainFunction(void);

#endif /* BSWSTACK_H */
