/*
 * Eth_Cfg.c - Gia tri cau hinh Eth Driver (thay cho file sinh tu cong cu).
 * Dia chi MAC lay giong LWIP/Target/ethernetif.c (low_level_init): 00:80:E1:00:00:00.
 */
#include "Eth.h"

static const Eth_CtrlConfigType Eth_CtrlConfig[ETH_MAX_CTRLS_SUPPORTED] =
{
  {
    .PhysAddr          = { 0x00U, 0x80U, 0xE1U, 0x00U, 0x00U, 0x00U },
    .EnableMii         = TRUE,
    .Default100M       = TRUE,
    .DefaultFullDuplex = TRUE,
    .PassAllMulticast  = TRUE,   /* de bai 12+ (IGMP, mDNS...) nhan duoc multicast */
  },
};

const Eth_ConfigType Eth_Config =
{
  .CtrlConfig = Eth_CtrlConfig,
  .NumCtrls   = ETH_MAX_CTRLS_SUPPORTED,
};
