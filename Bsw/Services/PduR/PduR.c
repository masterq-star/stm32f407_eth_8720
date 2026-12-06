/*
 * PduR.c - PDU Router rut gon (IF, khong bo dem). Bai 12.
 */
#include "PduR.h"
#include "SoAd.h"
#include <string.h>

static const PduR_PBConfigType *s_cfg = NULL_PTR;
static boolean s_init = FALSE;
static PduR_ComRxIndicationHookType   s_comRx = NULL_PTR;
static PduR_ComTxConfirmationHookType s_comTxConf = NULL_PTR;
static PduR_Lsn_DiagType s_diag;

void PduR_Init(const PduR_PBConfigType *ConfigPtr)
{
  if ((ConfigPtr == NULL_PTR) || (ConfigPtr->NumSoAdRx > PDUR_NUM_SOAD_RX))
  {
    return;
  }
  s_cfg = ConfigPtr;
  memset(&s_diag, 0, sizeof(s_diag));
  s_init = TRUE;
}

void PduR_SetComHooks(PduR_ComRxIndicationHookType RxHook, PduR_ComTxConfirmationHookType TxConfHook)
{
  s_comRx = RxHook;
  s_comTxConf = TxConfHook;
}

void PduR_SoAdIfRxIndication(PduIdType RxPduId, const PduInfoType *PduInfoPtr)
{
  const PduR_RoutingPathType *rp;
  uint8 i;

  if ((s_init != TRUE) || (RxPduId >= s_cfg->NumSoAdRx) || (PduInfoPtr == NULL_PTR))
  {
    return;
  }
  s_diag.rxFromSoAd[RxPduId]++;
  s_diag.lastRxPduId = RxPduId;
  rp = &s_cfg->SoAdRx[RxPduId];

  /* 1:n - giao cho tung dich. PduInfoPtr chi hop le trong ham nay: dich nao can giu thi tu chep. */
  for (i = 0U; (i < rp->NumDest) && (i < PDUR_MAX_DEST_PER_PATH); i++)
  {
    const PduR_DestPduType *d = &rp->Dest[i];
    if (d->Module == PDUR_DEST_COM)
    {
      s_diag.toCom++;
      if (s_comRx != NULL_PTR) { s_comRx(d->DestPduId, PduInfoPtr); }
    }
    else
    {
      /* Gateway IF truc tiep ("on the fly"): gui ngay, khong bo dem. Dich chua ONLINE -> mat PDU */
      if (SoAd_IfTransmit(d->DestPduId, PduInfoPtr) == E_OK) { s_diag.gwForwarded++; }
      else { s_diag.gwFailed++; }
    }
  }
}

void PduR_SoAdIfTxConfirmation(PduIdType TxPduId, Std_ReturnType result)
{
  PduIdType com;

  if ((s_init != TRUE) || (TxPduId >= s_cfg->NumSoAdTx))
  {
    return;
  }
  com = s_cfg->SoAdTxToCom[TxPduId];
  if (com == PDUR_COM_NONE)
  {
    s_diag.txConfGw++;                                /* PDU gateway: khong ai o tren can biet */
    return;
  }
  s_diag.txConfCom++;
  if (s_comTxConf != NULL_PTR) { s_comTxConf(com, result); }
}

Std_ReturnType PduR_ComTransmit(PduIdType TxPduId, const PduInfoType *PduInfoPtr)
{
  Std_ReturnType r;

  if ((s_init != TRUE) || (TxPduId >= s_cfg->NumComTx) || (PduInfoPtr == NULL_PTR))
  {
    return E_NOT_OK;
  }
  r = SoAd_IfTransmit(s_cfg->ComTxToSoAd[TxPduId], PduInfoPtr);
  if (r == E_OK) { s_diag.comTx++; } else { s_diag.comTxFailed++; }
  return r;
}

const PduR_Lsn_DiagType *PduR_Lsn_GetDiag(void)
{
  return &s_diag;
}
