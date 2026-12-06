/*
 * Eth_Cfg.h - Cau hinh tinh cua Eth Driver (thay cho file sinh tu cong cu cau hinh AUTOSAR).
 *
 * Anh xa sang tham so ECUC cua Eth SWS (de doi chieu, ten chinh xac xem SWS ban ban dung):
 *   EthGeneral/EthDevErrorDetect     -> ETH_DEV_ERROR_DETECT
 *   EthGeneral/EthVersionInfoApi     -> ETH_VERSION_INFO_API
 *   EthGeneral/EthMainFunctionPeriod -> ETH_MAIN_FUNCTION_PERIOD_MS (chi de ghi chu)
 *   EthCtrlConfig/EthCtrlIdx         -> chi so trong mang Eth_CtrlConfig[] (chi co 0)
 *   EthCtrlConfig/EthCtrlPhyAddress  -> Eth_CtrlConfigType.PhysAddr (dia chi MAC)
 *   EthCtrlConfig/EthCtrlEnableMii   -> Eth_CtrlConfigType.EnableMii
 *   EthCtrlConfig/EthCtrlEnableRxInterrupt, EthCtrlEnableTxInterrupt -> STD_OFF (driver nay chi polling)
 *   So buffer / do dai buffer Rx, Tx (R4.2: EthRxBufTotal, EthTxBufTotal, EthCtrlRxBufLenByte,
 *     EthCtrlTxBufLenByte; R4.4 dua vao container Ingress/Egress FIFO) -> ETH_RX_BUF_TOTAL ...
 */
#ifndef ETH_CFG_H
#define ETH_CFG_H

#include "Std_Types.h"

/* ---------- EthGeneral ---------- */
#define ETH_DEV_ERROR_DETECT          STD_ON   /* kiem tra tham so, dem loi vao Eth_Stm32_Stats.detErrors */
#define ETH_VERSION_INFO_API          STD_ON
#define ETH_MAIN_FUNCTION_PERIOD_MS   10U      /* chu ky goi Eth_MainFunction (chi de ghi chu) */

/* So controller (STM32F407 chi co 1 khoi ETH) */
#define ETH_MAX_CTRLS_SUPPORTED       1U

/* Ten tuong trung cho chi so controller (kieu ten sinh tu cong cu: EthConf_EthCtrlConfig_<ten>) */
#define EthConf_EthCtrlConfig_EthCtrl0  0U

/* ---------- Bo dem (cap phat tinh trong SRAM, KHONG duoc dat o CCM RAM: DMA khong doc duoc) ---------- */
#define ETH_RX_BUF_TOTAL              8U       /* so descriptor + buffer nhan */
#define ETH_TX_BUF_TOTAL              4U       /* so descriptor + buffer gui */
#define ETH_RX_BUF_LEN_BYTE           1536U    /* phai la boi so cua 4, >= 1518 + du phong */
#define ETH_TX_BUF_LEN_BYTE           1536U

/* Do dai header Ethernet: 6 dich + 6 nguon + 2 EtherType */
#define ETH_HEADER_LEN                14U
/* Payload lon nhat ma Eth_ProvideTxBuffer cap: MTU 1500 + 4 byte VLAN tag (EthIf chen tag vao dau payload) */
#define ETH_MAX_PAYLOAD_LEN           1504U

/* Kiem checksum IP/TCP/UDP cua frame NHAN bang phan cung (MACCR.IPCO).
 * STD_OFF: MAC giao moi frame dung CRC, khong kiem checksum (bit ES de hieu nhat).
 * Luu y: lwipopts.h co CHECKSUM_CHECK_* = 0, nen khi chay lwIP tren driver nay (bai 12) hoac bat
 * STD_ON, hoac doi CHECKSUM_CHECK_* = 1. Gui (Tx) LUON chen checksum bang phan cung (CIC = 11)
 * vi lwipopts.h co CHECKSUM_GEN_* = 0. */
#define ETH_RX_CHECKSUM_OFFLOAD       STD_OFF

/* ---------- Thoi gian cho (ms) ---------- */
#define ETH_SWRESET_TIMEOUT_MS        500U     /* cho DMABMR.SR tu xoa (can REF_CLK 50 MHz tu PHY) */
#define ETH_MII_TIMEOUT_MS            5U       /* cho MACMIIAR.MB ve 0 */
#define ETH_FLUSH_TIMEOUT_MS          10U      /* cho DMAOMR.FTF ve 0 */

/* So vong lap tre sau khi ghi MACCR (RM0090: cho it nhat 4 chu ky TX_CLK/RX_CLK) */
#define ETH_REG_WRITE_DELAY_LOOPS     2000U

/* Cau hinh cho mot controller (con tro duoc truyen vao Eth_Init) */
typedef struct
{
  uint8   PhysAddr[6];       /* dia chi MAC mac dinh */
  boolean EnableMii;         /* TRUE: cho phep Eth_ReadMii / Eth_WriteMii */
  boolean Default100M;       /* toc do MAC luc khoi tao, truoc khi biet PHY (TRUE = 100 Mbit/s) */
  boolean DefaultFullDuplex; /* duplex MAC luc khoi tao */
  boolean PassAllMulticast;  /* TRUE: nhan moi frame multicast (MACFFR.PAM) */
} Eth_CtrlConfigType;

/* Cau truc goc cua cau hinh (Eth_ConfigType trong SWS: noi dung do nha cung cap tu dinh) */
typedef struct
{
  const Eth_CtrlConfigType *CtrlConfig;  /* mang ETH_MAX_CTRLS_SUPPORTED phan tu */
  uint8                     NumCtrls;
} Eth_ConfigType;

/* Bo cau hinh duy nhat, dinh nghia trong Eth_Cfg.c */
extern const Eth_ConfigType Eth_Config;

#endif /* ETH_CFG_H */
