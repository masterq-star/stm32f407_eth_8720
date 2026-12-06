/*
 * PduR.h - PDU Router (rut gon, chi IF). Bai 12: docs/lesson12-soad-pdur.html
 *
 * PduR khong biet socket hay IP: no chi nhin PDU ID va tra bang dinh tuyen tinh.
 *   - Duong Rx: SoAd -> PduR_SoAdIfRxIndication(RxPduId) -> 1..n dich:
 *       dich "Com" (ung dung) va/hoac dich SoAd (gateway: gui lai ngay ra socket khac, khong bo dem).
 *   - Duong Tx: Com -> PduR_ComTransmit(TxPduId) -> SoAd_IfTransmit(SoAd TxPduId).
 *   - TxConfirmation: SoAd -> PduR_SoAdIfTxConfirmation -> Com (neu PDU do Com gui) hoac chi dem (gateway).
 *
 * LECH SWS / DON GIAN HOA:
 *   - Khong co module Com: dich "Com" la 2 hook do bai hoc dang ky (PduR_SetComHooks).
 *   - Khong TP, khong gateway co bo dem (FIFO), khong routing path group, khong multicast toi nhieu
 *     tang duoi cung loai ngoai vi du 1:n trong cau hinh.
 *
 * Phu thuoc: PduR.c -> SoAd.h
 */
#ifndef PDUR_H
#define PDUR_H

#include "ComStack_Types.h"
#include "PduR_SoAd.h"
#include "PduR_Com.h"

/* ---------- Cau hinh (thay cho PduR_PBcfg) ---------- */
typedef enum
{
  PDUR_DEST_COM  = 0,     /* "Com" = ung dung bai 12 */
  PDUR_DEST_SOAD = 1      /* gui ra SoAd (gateway) */
} PduR_DestModuleType;

#define PDUR_MAX_DEST_PER_PATH   2U

typedef struct
{
  PduR_DestModuleType Module;
  PduIdType           DestPduId;   /* Com: Rx PDU cua Com; SoAd: SoAd TxPduId */
} PduR_DestPduType;

typedef struct
{
  uint8            NumDest;
  PduR_DestPduType Dest[PDUR_MAX_DEST_PER_PATH];
} PduR_RoutingPathType;

/* PDU ID phia Com (ung dung bai 12) */
#define PduRConf_ComRx_UdpCmd     0U   /* tu SoAd Rx 0 (UDP 0x100) */
#define PduRConf_ComRx_GwCopy     1U   /* ban sao cua SoAd Rx 1 (UDP 0x200) dang duoc gateway sang TCP */
#define PduRConf_ComRx_TcpCmd     2U   /* tu SoAd Rx 2 (TCP 0x300) */
#define PduRConf_ComTx_UdpEcho    0U   /* -> SoAd Tx 0 (UDP 0x101) */
#define PduRConf_ComTx_TcpEcho    1U   /* -> SoAd Tx 1 (TCP 0x301) */
#define PduRConf_ComTx_UdpStatus  2U   /* -> SoAd Tx 4 (UDP 0x500) */
#define PDUR_NUM_COM_TX           3U
#define PDUR_NUM_SOAD_RX          4U
#define PDUR_NUM_SOAD_TX          5U
#define PDUR_COM_NONE             0xFFFFU

typedef struct
{
  const PduR_RoutingPathType *SoAdRx;      /* chi so = SoAd Rx PDU */
  uint8                       NumSoAdRx;
  const PduIdType            *ComTxToSoAd; /* chi so = Com Tx PDU, gia tri = SoAd TxPduId */
  uint8                       NumComTx;
  const PduIdType            *SoAdTxToCom; /* chi so = SoAd TxPduId, gia tri = Com Tx PDU hoac PDUR_COM_NONE */
  uint8                       NumSoAdTx;
} PduR_PBConfigType;

extern const PduR_PBConfigType PduR_Config;

/* ================= API chuan ================= */
void PduR_Init(const PduR_PBConfigType *ConfigPtr);

/* ================= Rieng cho bai hoc ================= */
/* Thay cho Com_RxIndication / Com_TxConfirmation */
typedef void (*PduR_ComRxIndicationHookType)(PduIdType RxPduId, const PduInfoType *PduInfoPtr);
typedef void (*PduR_ComTxConfirmationHookType)(PduIdType TxPduId, Std_ReturnType result);
void PduR_SetComHooks(PduR_ComRxIndicationHookType RxHook, PduR_ComTxConfirmationHookType TxConfHook);

typedef struct
{
  uint32 rxFromSoAd[PDUR_NUM_SOAD_RX];   /* so PDU nhan theo SoAd Rx PDU */
  uint32 toCom;                          /* so lan giao cho "Com" */
  uint32 gwForwarded;                    /* gateway: SoAd_IfTransmit thanh cong */
  uint32 gwFailed;                       /* gateway: SoCon dich chua ONLINE... */
  uint32 comTx, comTxFailed;
  uint32 txConfCom, txConfGw;
  uint32 lastRxPduId;
} PduR_Lsn_DiagType;

const PduR_Lsn_DiagType *PduR_Lsn_GetDiag(void);

#endif /* PDUR_H */
