/*
 * EthTrcv_Cfg.c - Gia tri cau hinh EthTrcv (thay cho file sinh tu cong cu).
 * LAN8720A cua mach o dia chi MDIO 1 (da xac nhan tren phan cung, xem dbg_phy_addr).
 */
#include "EthTrcv.h"
#include "Eth_Cfg.h"

static const EthTrcv_TrcvConfigType EthTrcv_TrcvConfig[ETHTRCV_MAX_TRCVS] =
{
  {
    .CtrlIdx        = EthConf_EthCtrlConfig_EthCtrl0,
    .MiiIdx         = 1U,
    .AutoNegEnabled = TRUE,
    .BaudRate       = ETHTRCV_BAUD_RATE_100MBIT,
    .DuplexMode     = ETHTRCV_DUPLEX_MODE_FULL,
  },
};

const EthTrcv_ConfigType EthTrcv_Config =
{
  .TrcvConfig = EthTrcv_TrcvConfig,
  .NumTrcvs   = ETHTRCV_MAX_TRCVS,
};
