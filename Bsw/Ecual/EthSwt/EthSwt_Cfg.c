/*
 * EthSwt_Cfg.c - Gia tri cau hinh EthSwt (thay cho file sinh tu cong cu). Bai 17.
 *
 *   P0 Host   -> Eth controller 0 (EthIf/TcpIp), PVID 1, hoc MAC
 *   P1 Uplink -> Eth controller 0 + EthTrcv 0 (LAN8720A), PVID 1, hoc MAC
 *   P2, P3    -> cong ao cho 2 "ECU ao" cua bai hoc, PVID 1, hoc MAC
 *   Dong ARL tinh: MAC cua Eth controller (00:80:E1:00:00:00) tren P0, them tu dong o EthSwt_Init.
 *   Tuoi ARL mac dinh 300 s (bai hoc doi luc chay bang EthSwt_Lsn_SetAgingTime).
 */
#include "EthSwt.h"
#include "Eth_Cfg.h"
#include "EthTrcv_Cfg.h"

#if (ETHSWT_NUM_PORTS > 8U)
#error "ETHSWT_NUM_PORTS toi da 8 (mat na cong 8 bit)"
#endif

static const EthSwt_PortConfigType EthSwt_PortConfig[ETHSWT_NUM_PORTS] =
{
  /* P0 */ { .Role = (uint8)ETHSWT_LSN_PORT_HOST, .EthCtrlIdx = EthConf_EthCtrlConfig_EthCtrl0,
             .TrcvIdx = ETHSWT_TRCV_NONE, .Pvid = ETHSWT_DEFAULT_VID,
             .MacLearning = (uint8)ETHSWT_MACLEARNING_HWENABLED },
  /* P1 */ { .Role = (uint8)ETHSWT_LSN_PORT_PHY, .EthCtrlIdx = EthConf_EthCtrlConfig_EthCtrl0,
             .TrcvIdx = EthTrcvConf_EthTrcvConfig_EthTrcv0, .Pvid = ETHSWT_DEFAULT_VID,
             .MacLearning = (uint8)ETHSWT_MACLEARNING_HWENABLED },
  /* P2 */ { .Role = (uint8)ETHSWT_LSN_PORT_VIRTUAL, .EthCtrlIdx = 0U,
             .TrcvIdx = ETHSWT_TRCV_NONE, .Pvid = ETHSWT_DEFAULT_VID,
             .MacLearning = (uint8)ETHSWT_MACLEARNING_HWENABLED },
  /* P3 */ { .Role = (uint8)ETHSWT_LSN_PORT_VIRTUAL, .EthCtrlIdx = 0U,
             .TrcvIdx = ETHSWT_TRCV_NONE, .Pvid = ETHSWT_DEFAULT_VID,
             .MacLearning = (uint8)ETHSWT_MACLEARNING_HWENABLED },
};

const EthSwt_ConfigType EthSwt_Config =
{
  .Port              = EthSwt_PortConfig,
  .NumPorts          = ETHSWT_NUM_PORTS,
  .StaticArl         = NULL_PTR,   /* vi du: { {0x02,0,0,0,0,0x02}, 1U, EthSwtConf_EthSwtPort_VEcuA } */
  .NumStaticArl      = 0U,
  .ArlAgingTimeS     = ETHSWT_ARL_AGING_DEFAULT_S,
  .HostMacStatic     = TRUE,
  .UplinkPromiscuous = TRUE,
};
