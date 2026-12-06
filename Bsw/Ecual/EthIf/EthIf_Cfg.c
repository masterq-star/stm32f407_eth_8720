/*
 * EthIf_Cfg.c - Gia tri cau hinh EthIf (thay cho file sinh tu cong cu). Bai 10.
 *
 *   EthIfCtrl 0 -> Eth controller 0 + EthTrcv 0 (LAN8720A), khong VLAN, MTU 1500.
 *   EtherType 0x0800 (IPv4) va 0x0806 (ARP) -> owner 0 = TcpIp (TcpIp_RxIndication).
 *   EtherType khac: khong co owner -> EthIf bo frame (dem rxNoOwner), tru khi bai hoc
 *   dang ky them owner luc chay bang EthIf_Lsn_RegisterFrameOwner (KHONG co trong SWS).
 *
 * Vi du them controller EthIf ao cho VLAN 10 tren cung Eth controller (bai 13):
 *   { .EthCtrlIdx = 0, .EthTrcvIdx = 0, .VlanId = 10, .Mtu = 1500 }   va tang ETHIF_MAX_CTRLS.
 */
#include "EthIf.h"
#include "TcpIp_Cbk.h"
#include "Eth_Cfg.h"
#include "EthTrcv_Cfg.h"

#if (ETHIF_MAX_TX_BUFS < ETH_TX_BUF_TOTAL)
#error "ETHIF_MAX_TX_BUFS phai >= ETH_TX_BUF_TOTAL"
#endif
#if (ETHIF_MAX_ETH_CTRLS < ETH_MAX_CTRLS_SUPPORTED)
#error "ETHIF_MAX_ETH_CTRLS phai >= ETH_MAX_CTRLS_SUPPORTED"
#endif

static const EthIf_CtrlConfigType EthIf_CtrlConfig[ETHIF_MAX_CTRLS] =
{
  { .EthCtrlIdx = EthConf_EthCtrlConfig_EthCtrl0, .EthTrcvIdx = EthTrcvConf_EthTrcvConfig_EthTrcv0,
    .VlanId = ETHIF_VLAN_NONE, .Mtu = 1500U },
};

static const EthIf_FrameOwnerConfigType EthIf_FrameOwnerConfig[] =
{
  { .FrameType = ETHIF_FRAMETYPE_IPV4, .Owner = ETHIF_OWNER_TCPIP },
  { .FrameType = ETHIF_FRAMETYPE_ARP,  .Owner = ETHIF_OWNER_TCPIP },
};

/* EthIfRxIndicationConfig / EthIfTxConfirmationConfig: chi so = owner */
static const EthIf_UlRxIndicationType EthIf_RxIndicationConfig[ETHIF_NUM_STATIC_OWNERS] =
{
  TcpIp_RxIndication,
};
static const EthIf_UlTxConfirmationType EthIf_TxConfirmationConfig[ETHIF_NUM_STATIC_OWNERS] =
{
  NULL_PTR,   /* TcpIp (lwIP) khong can biet frame nao da gui xong */
};

const EthIf_ConfigType EthIf_Config =
{
  .Ctrl                = EthIf_CtrlConfig,
  .NumCtrls            = ETHIF_MAX_CTRLS,
  .FrameOwner          = EthIf_FrameOwnerConfig,
  .NumFrameOwners      = (uint8)(sizeof(EthIf_FrameOwnerConfig) / sizeof(EthIf_FrameOwnerConfig[0])),
  .RxIndication        = EthIf_RxIndicationConfig,
  .TxConfirmation      = EthIf_TxConfirmationConfig,
  .NumOwners           = ETHIF_NUM_STATIC_OWNERS,
  .TrcvLinkStateChg    = NULL_PTR,  /* chi EthSM can biet link (EthIf goi EthSM_TrcvLinkStateChg truc tiep) */
  .NumTrcvLinkStateChg = 0U,
  .RxFramesPerCall     = 8U,
};
