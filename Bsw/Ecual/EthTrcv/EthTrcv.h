/*
 * EthTrcv.h - Ethernet Transceiver Driver cho LAN8720A (ECU Abstraction).
 * Bai 9: docs/lesson09-ethtrcv.html
 *
 * Theo AUTOSAR R4.4 SWS Ethernet Transceiver Driver (rut gon, khong wakeup, khong cable diagnostic).
 * Moi truy cap thanh ghi PHY di qua EthIf_ReadMii / EthIf_WriteMii -> Eth_ReadMii / Eth_WriteMii.
 * Thay the cho Drivers/BSP/Components/lan8742 khi dung stack AUTOSAR (bai 9 tro di).
 *
 * Phu thuoc: EthTrcv.h -> Eth_GeneralTypes.h, EthTrcv_Cfg.h ; EthTrcv.c -> EthIf.h, stm32f4xx_hal.h (HAL_GetTick)
 */
#ifndef ETHTRCV_H
#define ETHTRCV_H

#include "Eth_GeneralTypes.h"
#include "EthTrcv_Cfg.h"

#define ETHTRCV_VENDOR_ID           0x00FFU
#define ETHTRCV_MODULE_ID           73U
#define ETHTRCV_SW_MAJOR_VERSION    1U
#define ETHTRCV_SW_MINOR_VERSION    0U
#define ETHTRCV_SW_PATCH_VERSION    0U

/* Thanh ghi PHY (IEEE 802.3 clause 22 + rieng LAN8720A) */
#define ETHTRCV_REG_BCR       0U
#define ETHTRCV_REG_BSR       1U
#define ETHTRCV_REG_ID1       2U
#define ETHTRCV_REG_ID2       3U
#define ETHTRCV_REG_ANAR      4U
#define ETHTRCV_REG_ANLPAR    5U
#define ETHTRCV_REG_PHYSCSR  31U

#define ETHTRCV_BCR_RESET        0x8000U
#define ETHTRCV_BCR_SPEED_100    0x2000U
#define ETHTRCV_BCR_ANEN         0x1000U
#define ETHTRCV_BCR_PDN          0x0800U   /* power down */
#define ETHTRCV_BCR_RESTART_AN   0x0200U
#define ETHTRCV_BCR_FULL_DUPLEX  0x0100U
#define ETHTRCV_BSR_LINK         0x0004U   /* latched-low: doc 2 lan de lay trang thai hien tai */
#define ETHTRCV_BSR_AN_DONE      0x0020U
#define ETHTRCV_PHYSCSR_AUTODONE 0x1000U
#define ETHTRCV_PHYSCSR_SPEED_MSK 0x001CU  /* bit [4:2]: 001=10HD 101=10FD 010=100HD 110=100FD */

/* ================= API chuan (SWS EthTrcv R4.4) ================= */
void           EthTrcv_Init(const EthTrcv_ConfigType *CfgPtr);
Std_ReturnType EthTrcv_SetTransceiverMode(uint8 TrcvIdx, EthTrcv_ModeType CtrlMode);
Std_ReturnType EthTrcv_GetTransceiverMode(uint8 TrcvIdx, EthTrcv_ModeType *TrcvModePtr);
Std_ReturnType EthTrcv_StartAutoNegotiation(uint8 TrcvIdx);
Std_ReturnType EthTrcv_GetLinkState(uint8 TrcvIdx, EthTrcv_LinkStateType *LinkStatePtr);
Std_ReturnType EthTrcv_GetBaudRate(uint8 TrcvIdx, EthTrcv_BaudRateType *BaudRatePtr);
Std_ReturnType EthTrcv_GetDuplexMode(uint8 TrcvIdx, EthTrcv_DuplexModeType *DuplexModePtr);
void           EthTrcv_MainFunction(void);
#if (ETHTRCV_VERSION_INFO_API == STD_ON)
void           EthTrcv_GetVersionInfo(Std_VersionInfoType *VersionInfoPtr);
#endif

/* ================= API rieng (KHONG co trong SWS) ================= */
typedef struct
{
  uint16 phyId1;        /* LAN8720A: 0x0007 */
  uint16 phyId2;        /* LAN8720A: 0xC0Fx */
  uint16 lastBcr;       /* gia tri doc gan nhat */
  uint16 lastBsr;
  uint16 lastPhyscsr;
  uint32 linkChanges;   /* so lan EthTrcv_MainFunction thay link doi */
  uint32 miiErrors;     /* EthIf_ReadMii/WriteMii that bai */
  uint32 detErrors;     /* sai tham so / chua init */
  EthTrcv_LinkStateType linkState;  /* cap nhat boi EthTrcv_MainFunction */
} EthTrcv_Lan8720_DiagType;

void EthTrcv_Lan8720_GetDiag(uint8 TrcvIdx, EthTrcv_Lan8720_DiagType *DiagPtr);

#endif /* ETHTRCV_H */
