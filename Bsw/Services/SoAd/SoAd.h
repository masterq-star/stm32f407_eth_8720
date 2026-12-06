/*
 * SoAd.h - Socket Adaptor. Bai 12: docs/lesson12-soad-pdur.html
 *
 * Theo AUTOSAR R4.x SWS SoAd, rut gon:
 *   - Chi IF-API (SoAd_IfTransmit, PduR_SoAdIfRxIndication/TxConfirmation). Khong TP-API.
 *   - Socket connection tinh: UDP (remote wildcard) va TCP server (1 ket noi).
 *   - PDU header tuy chon: 4 byte ID + 4 byte do dai, big endian; nhieu PDU trong 1 datagram/stream.
 *   - Trang thai SoCon: OFFLINE / RECONNECT / ONLINE, bao len qua hook (xem ben duoi).
 *   - Chay tren TcpIp (lop boc lwIP) qua API kieu SWS TcpIp.
 *
 * LECH SWS / DON GIAN HOA (co chu y):
 *   - SoConModeChg: SWS goi <Up>_SoConModeChg cua module tang tren duoc cau hinh. O day goi 1 hook
 *     duy nhat do bai hoc dang ky (SoAd_SetSoConModeChgHook).
 *   - Khong TCP client (TcpInitiate = TRUE), khong SoConGroup nhieu SoCon, khong Routing Group,
 *     khong Best Match: header ID chi so khop chinh xac.
 *   - UDP TxConfirmation bao trong SoAd_MainFunction ke tiep; TCP bao khi TcpIp bao byte da duoc ACK.
 *
 * Phu thuoc: SoAd.c -> TcpIp.h, PduR_SoAd.h
 */
#ifndef SOAD_H
#define SOAD_H

#include "ComStack_Types.h"
#include "TcpIp_GeneralTypes.h"
#include "SoAd_Cfg.h"
#include "SoAd_Cbk.h"

typedef uint16 SoAd_SoConIdType;

typedef enum
{
  SOAD_SOCON_ONLINE    = 0,
  SOAD_SOCON_RECONNECT = 1,
  SOAD_SOCON_OFFLINE   = 2
} SoAd_SoConModeType;

/* ================= API chuan (tap con) ================= */
void           SoAd_Init(const SoAd_ConfigType *SoAdConfigPtr);
Std_ReturnType SoAd_IfTransmit(PduIdType TxPduId, const PduInfoType *PduInfoPtr);
Std_ReturnType SoAd_OpenSoCon(SoAd_SoConIdType SoConId);
Std_ReturnType SoAd_CloseSoCon(SoAd_SoConIdType SoConId, boolean abort);
void           SoAd_GetSoConMode(SoAd_SoConIdType SoConId, SoAd_SoConModeType *ModePtr);
Std_ReturnType SoAd_GetRemoteAddr(SoAd_SoConIdType SoConId, TcpIp_SockAddrType *IpAddrPtr);
void           SoAd_MainFunction(void);

/* ================= Rieng cho bai hoc ================= */
typedef void (*SoAd_SoConModeChgHookType)(SoAd_SoConIdType SoConId, SoAd_SoConModeType Mode);
void SoAd_SetSoConModeChgHook(SoAd_SoConModeChgHookType Hook);

/* Doc header PDU: 8 byte dau cua Buf. Tra E_NOT_OK neu Len < 8. (Bai 12.4 so sanh voi ham nguoi hoc) */
Std_ReturnType SoAd_Lsn_DecodeHeader(const uint8 *Buf, uint32 Len, uint32 *PduIdPtr, uint32 *PduLenPtr);

typedef struct
{
  SoAd_SoConModeType mode[SOAD_MAX_SOCON];
  uint32 remoteIp[SOAD_MAX_SOCON];     /* thu tu lwIP */
  uint16 remotePort[SOAD_MAX_SOCON];
  uint32 modeChanges;
  uint32 rxPdus;            /* PDU da giao PduR */
  uint32 rxUnknownId;       /* header ID khong co trong SoAdSocketRoute */
  uint32 rxHdrErrors;       /* do dai trong header sai / qua lon */
  uint32 rxFilterDrop;      /* datagram UDP tu dia chi khac remote dang ONLINE */
  uint32 rxTcpSegments;     /* so doan TCP nhan */
  uint32 txPdus;            /* SoAd_IfTransmit thanh cong */
  uint32 txFailed;          /* SoCon khong ONLINE / TcpIp tu choi */
  uint32 txConfirmed;
  uint32 lastRxHeaderId;
  uint32 lastRxLen;
} SoAd_Lsn_DiagType;

const SoAd_Lsn_DiagType *SoAd_Lsn_GetDiag(void);

#endif /* SOAD_H */
