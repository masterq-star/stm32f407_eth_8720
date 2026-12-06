/*
 * BswStack.c - "EcuM + OS" thu nho cho bai 10-12. Xem BswStack.h.
 */
#include "BswStack.h"
#include "Eth.h"
#include "EthTrcv.h"
#include "EthIf.h"
#include "TcpIp.h"
#include "EthSM.h"
#include "ComM.h"
#include "SoAd.h"
#include "PduR.h"
#include "stm32f4xx_hal.h"

static BswStack_LevelType s_level = BSWSTACK_LEVEL_TCPIP;
static boolean s_init = FALSE;
static uint32 s_t10 = 0U, s_t100 = 0U;

void BswStack_Init(BswStack_LevelType Level)
{
  s_level = Level;

  /* Thu tu kieu EcuM: driver (MCAL) -> ECU abstraction -> service */
  Eth_Init(&Eth_Config);                 /* reset MAC/DMA, mode DOWN */
  EthTrcv_Init(&EthTrcv_Config);         /* can Eth_ReadMii */
  EthIf_Init(&EthIf_Config);
  TcpIp_Init(&TcpIp_Config);             /* chuyen gnetif.linkoutput sang EthIf, link netif xuong */
  if (Level >= BSWSTACK_LEVEL_ETHSM)
  {
    EthSM_Init(&EthSM_Config);
    ComM_Init(&ComM_Config);
  }
  if (Level >= BSWSTACK_LEVEL_SOAD)
  {
    SoAd_Init(&SoAd_Config);
    PduR_Init(&PduR_Config);
  }
  s_t10 = s_t100 = HAL_GetTick();
  s_init = TRUE;
}

void BswStack_MainFunction(void)
{
  uint32 now;

  if (s_init != TRUE)
  {
    return;
  }
  /* Nhanh: lay frame nhan, giai phong buffer gui */
  EthIf_MainFunctionRx();
  EthIf_MainFunctionTx();

  now = HAL_GetTick();
  if ((now - s_t10) >= 10U)
  {
    s_t10 = now;
    TcpIp_MainFunction();
    if (s_level >= BSWSTACK_LEVEL_ETHSM)
    {
      EthSM_MainFunction();
      ComM_MainFunction_0();
    }
    if (s_level >= BSWSTACK_LEVEL_SOAD)
    {
      SoAd_MainFunction();
    }
    Eth_MainFunction();
  }
  if ((now - s_t100) >= 100U)
  {
    s_t100 = now;
    EthIf_MainFunctionState();
    EthTrcv_MainFunction();
  }
}
