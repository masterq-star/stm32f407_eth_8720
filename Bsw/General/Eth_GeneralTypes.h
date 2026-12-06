/*
 * Eth_GeneralTypes.h - Kieu du lieu dung chung cho Eth, EthTrcv, EthIf (tap con, theo AUTOSAR R4.4).
 *
 * Trong AUTOSAR, file nay thuoc "Eth stack" va duoc Eth, EthTrcv, EthIf, EthSM cung include.
 * Chi khai bao nhung gi bai 8-12 can, giu nguyen ten va gia tri chuan.
 */
#ifndef ETH_GENERALTYPES_H
#define ETH_GENERALTYPES_H

#include "Std_Types.h"
#include "ComStack_Types.h"

/* ===================== Eth Driver ===================== */

/* Trang thai module (Eth_StateType) */
typedef enum
{
  ETH_STATE_UNINIT = 0,   /* chua goi Eth_Init */
  ETH_STATE_INIT   = 1    /* da khoi tao */
} Eth_StateType;

/* Che do controller (Eth_ModeType) */
typedef enum
{
  ETH_MODE_DOWN   = 0,    /* MAC/DMA tat, khong gui/nhan */
  ETH_MODE_ACTIVE = 1     /* dang gui/nhan */
} Eth_ModeType;

/* EtherType, vi du 0x0800 = IPv4, 0x0806 = ARP, 0x86DD = IPv6, 0x8100 = VLAN */
typedef uint16 Eth_FrameType;

/* Don vi du lieu cua driver. R4.4: uint8/uint16/uint32 tuy nen tang; o day uint8 */
typedef uint8 Eth_DataType;

/* Chi so buffer gui do Eth_ProvideTxBuffer cap (R4.3+: uint32) */
typedef uint32 Eth_BufIdxType;

/* Ket qua cua Eth_Receive */
typedef enum
{
  ETH_RECEIVED                     = 0,  /* da lay 1 frame, khong con frame nao cho */
  ETH_NOT_RECEIVED                 = 1,  /* khong co frame nao */
  ETH_RECEIVED_MORE_DATA_AVAILABLE = 2   /* da lay 1 frame, con frame nua dang cho */
} Eth_RxStatusType;

/* Them / bot dia chi khoi bo loc (Eth_UpdatePhysAddrFilter) */
typedef enum
{
  ETH_ADD_TO_FILTER      = 0,
  ETH_REMOVE_FROM_FILTER = 1
} Eth_FilterActionType;

/* ===================== Eth Transceiver ===================== */

typedef enum
{
  ETHTRCV_STATE_UNINIT = 0,
  ETHTRCV_STATE_INIT   = 1
} EthTrcv_StateType;

/* Che do transceiver: DOWN = PHY tat (power down), ACTIVE = PHY chay */
typedef enum
{
  ETHTRCV_MODE_DOWN   = 0,
  ETHTRCV_MODE_ACTIVE = 1
} EthTrcv_ModeType;

/* Trang thai link vat ly */
typedef enum
{
  ETHTRCV_LINK_STATE_DOWN   = 0,
  ETHTRCV_LINK_STATE_ACTIVE = 1
} EthTrcv_LinkStateType;

/* Toc do */
typedef enum
{
  ETHTRCV_BAUD_RATE_10MBIT   = 0,
  ETHTRCV_BAUD_RATE_100MBIT  = 1,
  ETHTRCV_BAUD_RATE_1000MBIT = 2
} EthTrcv_BaudRateType;

/* Duplex */
typedef enum
{
  ETHTRCV_DUPLEX_MODE_HALF = 0,
  ETHTRCV_DUPLEX_MODE_FULL = 1
} EthTrcv_DuplexModeType;

#endif /* ETH_GENERALTYPES_H */
