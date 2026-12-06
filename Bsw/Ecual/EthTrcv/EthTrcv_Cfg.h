/*
 * EthTrcv_Cfg.h - Cau hinh tinh cua EthTrcv (LAN8720A), thay cho file sinh tu cong cu.
 *
 * Doi chieu voi SWS: cac tham so nay nam trong container EthTrcvConfig (chi so transceiver,
 * controller ma no gan vao, dia chi MII, bat auto-negotiation, toc do/duplex khi ep cung...).
 * Ten ECUC chinh xac khac nhau giua cac ban SWS; o day dung ten C de doc.
 */
#ifndef ETHTRCV_CFG_H
#define ETHTRCV_CFG_H

#include "Eth_GeneralTypes.h"

#define ETHTRCV_DEV_ERROR_DETECT     STD_ON   /* dem loi tham so vao diag.detErrors */
#define ETHTRCV_VERSION_INFO_API     STD_ON
#define ETHTRCV_MAX_TRCVS            1U

/* Ten tuong trung cho chi so transceiver */
#define EthTrcvConf_EthTrcvConfig_EthTrcv0   0U

/* STD_ON: EthTrcv_Init reset mem PHY (BCR bit 15). Lam link rot ~2-3 s, nen mac dinh tat. */
#define ETHTRCV_RESET_ON_INIT        STD_OFF
#define ETHTRCV_RESET_TIMEOUT_MS     500U

typedef struct
{
  uint8                  CtrlIdx;            /* Eth controller co bus MDIO noi toi PHY nay */
  uint8                  MiiIdx;             /* dia chi PHY tren MDIO: LAN8720A cua mach = 1 */
  boolean                AutoNegEnabled;     /* TRUE: auto-negotiation; FALSE: ep cung theo 2 truong duoi */
  EthTrcv_BaudRateType   BaudRate;           /* chi dung khi AutoNegEnabled = FALSE */
  EthTrcv_DuplexModeType DuplexMode;         /* chi dung khi AutoNegEnabled = FALSE */
} EthTrcv_TrcvConfigType;

typedef struct
{
  const EthTrcv_TrcvConfigType *TrcvConfig;  /* mang ETHTRCV_MAX_TRCVS phan tu */
  uint8                         NumTrcvs;
} EthTrcv_ConfigType;

/* Bo cau hinh duy nhat, dinh nghia trong EthTrcv_Cfg.c */
extern const EthTrcv_ConfigType EthTrcv_Config;

#endif /* ETHTRCV_CFG_H */
