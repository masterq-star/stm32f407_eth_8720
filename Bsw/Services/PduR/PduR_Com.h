/*
 * PduR_Com.h - API PduR danh cho Com (tang tren). Bai 12.
 * Du an khong co module Com: ung dung bai 12 dong vai "Com" va goi PduR_ComTransmit.
 */
#ifndef PDUR_COM_H
#define PDUR_COM_H

#include "ComStack_Types.h"

Std_ReturnType PduR_ComTransmit(PduIdType TxPduId, const PduInfoType *PduInfoPtr);

#endif /* PDUR_COM_H */
