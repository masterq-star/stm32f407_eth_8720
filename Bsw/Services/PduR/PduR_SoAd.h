/*
 * PduR_SoAd.h - API PduR danh cho SoAd (tang duoi, IF). Bai 12.
 * LUU Y phien ban: tham so result cua TxConfirmation co tu R4.4 (ban cu chi co TxPduId).
 */
#ifndef PDUR_SOAD_H
#define PDUR_SOAD_H

#include "ComStack_Types.h"

void PduR_SoAdIfRxIndication(PduIdType RxPduId, const PduInfoType *PduInfoPtr);
void PduR_SoAdIfTxConfirmation(PduIdType TxPduId, Std_ReturnType result);

#endif /* PDUR_SOAD_H */
