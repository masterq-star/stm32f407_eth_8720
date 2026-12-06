/*
 * ComStack_Types.h - Kieu du lieu chung cua communication stack AUTOSAR (tap con).
 * Dung boi Eth (BufReq_ReturnType), ComM/EthSM (NetworkHandleType), SoAd / PduR (PduInfoType, PduIdType).
 */
#ifndef COMSTACK_TYPES_H
#define COMSTACK_TYPES_H

#include "Std_Types.h"

/* Chi so cua mot PDU trong cau hinh (ID tinh, sinh boi cong cu cau hinh) */
typedef uint16 PduIdType;

/* Chi so mot kenh/mang (ComM channel, EthSM network...). Bai 11 */
typedef uint8 NetworkHandleType;

/* Do dai PDU tinh bang byte */
typedef uint16 PduLengthType;

/* Mo ta mot PDU: con tro du lieu + do dai. MetaDataPtr co tu R4.3, khong dung thi NULL_PTR */
typedef struct
{
  uint8        *SduDataPtr;
  uint8        *MetaDataPtr;
  PduLengthType SduLength;
} PduInfoType;

/* Ket qua khi xin cap buffer (vi du Eth_ProvideTxBuffer) */
typedef enum
{
  BUFREQ_OK       = 0,  /* cap duoc buffer */
  BUFREQ_E_NOT_OK = 1,  /* loi chung (sai tham so, chua khoi tao...) */
  BUFREQ_E_BUSY   = 2,  /* tam thoi het buffer, thu lai sau */
  BUFREQ_E_OVFL   = 3   /* yeu cau lon hon buffer lon nhat co the cap */
} BufReq_ReturnType;

#endif /* COMSTACK_TYPES_H */
