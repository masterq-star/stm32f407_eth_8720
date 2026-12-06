/*
 * PduR_Cfg.c - Bang dinh tuyen tinh cua bai 12.
 *
 *   SoAd Rx 0 (UDP 0x100) -> Com Rx UdpCmd                       (ung dung tra loi qua UDP 0x101)
 *   SoAd Rx 1 (UDP 0x200) -> SoAd Tx 2 (TCP 0x201) + Com GwCopy  (gateway UDP -> TCP, 1:n)
 *   SoAd Rx 2 (TCP 0x300) -> Com Rx TcpCmd                       (ung dung tra loi qua TCP 0x301)
 *   SoAd Rx 3 (TCP 0x400) -> SoAd Tx 3 (UDP 0x401)               (gateway TCP -> UDP)
 *
 *   Com Tx UdpEcho -> SoAd Tx 0 ; Com Tx TcpEcho -> SoAd Tx 1 ; Com Tx UdpStatus -> SoAd Tx 4
 */
#include "PduR.h"
#include "SoAd_Cfg.h"

static const PduR_RoutingPathType PduR_SoAdRxPaths[PDUR_NUM_SOAD_RX] =
{
  { 1U, { { PDUR_DEST_COM,  PduRConf_ComRx_UdpCmd } } },
  { 2U, { { PDUR_DEST_SOAD, SoAdConf_SoAdPduRoute_TcpGw }, { PDUR_DEST_COM, PduRConf_ComRx_GwCopy } } },
  { 1U, { { PDUR_DEST_COM,  PduRConf_ComRx_TcpCmd } } },
  { 1U, { { PDUR_DEST_SOAD, SoAdConf_SoAdPduRoute_UdpGw } } },
};

static const PduIdType PduR_ComTxToSoAd[PDUR_NUM_COM_TX] =
{
  SoAdConf_SoAdPduRoute_UdpEcho,
  SoAdConf_SoAdPduRoute_TcpEcho,
  SoAdConf_SoAdPduRoute_UdpStatus,
};

static const PduIdType PduR_SoAdTxToCom[PDUR_NUM_SOAD_TX] =
{
  PduRConf_ComTx_UdpEcho,     /* SoAd Tx 0 */
  PduRConf_ComTx_TcpEcho,     /* SoAd Tx 1 */
  PDUR_COM_NONE,              /* SoAd Tx 2: gateway */
  PDUR_COM_NONE,              /* SoAd Tx 3: gateway */
  PduRConf_ComTx_UdpStatus,   /* SoAd Tx 4 */
};

const PduR_PBConfigType PduR_Config =
{
  .SoAdRx = PduR_SoAdRxPaths,       .NumSoAdRx = PDUR_NUM_SOAD_RX,
  .ComTxToSoAd = PduR_ComTxToSoAd,  .NumComTx = PDUR_NUM_COM_TX,
  .SoAdTxToCom = PduR_SoAdTxToCom,  .NumSoAdTx = PDUR_NUM_SOAD_TX,
};
