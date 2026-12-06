/*
 * SoAd_Cfg.c - Gia tri cau hinh SoAd cho bai 12.
 *
 *  SoCon 0: UDP 50012, remote wildcard -> RECONNECT cho toi khi nhan datagram dau tien, roi ONLINE voi
 *           dia chi ben gui. Khong nhan gi 30 s -> quen remote, ve RECONNECT.
 *  SoCon 1: TCP server 50013, 1 ket noi -> RECONNECT (dang listen) / ONLINE (co client).
 *
 *  Nhan (Header ID -> PduR Rx PDU):            Gui (SoAd TxPduId -> SoCon, Header ID):
 *    UDP 0x00000100 -> 0                          0 -> UDP 0x00000101
 *    UDP 0x00000200 -> 1                          1 -> TCP 0x00000301
 *    TCP 0x00000300 -> 2                          2 -> TCP 0x00000201
 *    TCP 0x00000400 -> 3                          3 -> UDP 0x00000401
 *                                                 4 -> UDP 0x00000500
 */
#include "SoAd.h"

static const SoAd_SoConConfigType SoAd_SoConConfig[SOAD_MAX_SOCON] =
{
  { .Protocol = TCPIP_IPPROTO_UDP, .LocalPort = 50012U, .RemoteIp = 0U, .RemotePort = 0U,
    .TcpInitiate = FALSE, .PduHeaderEnable = TRUE, .UdpAliveTimeoutMs = 30000U, .AutomaticSetup = FALSE },
  { .Protocol = TCPIP_IPPROTO_TCP, .LocalPort = 50013U, .RemoteIp = 0U, .RemotePort = 0U,
    .TcpInitiate = FALSE, .PduHeaderEnable = TRUE, .UdpAliveTimeoutMs = 0U, .AutomaticSetup = FALSE },
};

static const SoAd_SocketRouteConfigType SoAd_SocketRouteConfig[SOAD_MAX_SOCKET_ROUTES] =
{
  { .SoConId = SoAdConf_SoAdSocketConnection_UdpSoCon, .RxPduHeaderId = 0x00000100UL, .RxPduId = 0U },
  { .SoConId = SoAdConf_SoAdSocketConnection_UdpSoCon, .RxPduHeaderId = 0x00000200UL, .RxPduId = 1U },
  { .SoConId = SoAdConf_SoAdSocketConnection_TcpSoCon, .RxPduHeaderId = 0x00000300UL, .RxPduId = 2U },
  { .SoConId = SoAdConf_SoAdSocketConnection_TcpSoCon, .RxPduHeaderId = 0x00000400UL, .RxPduId = 3U },
};

static const SoAd_PduRouteConfigType SoAd_PduRouteConfig[SOAD_MAX_PDU_ROUTES] =
{
  { .SoConId = SoAdConf_SoAdSocketConnection_UdpSoCon, .TxPduHeaderId = 0x00000101UL, .UpperTxPduId = 0U },
  { .SoConId = SoAdConf_SoAdSocketConnection_TcpSoCon, .TxPduHeaderId = 0x00000301UL, .UpperTxPduId = 1U },
  { .SoConId = SoAdConf_SoAdSocketConnection_TcpSoCon, .TxPduHeaderId = 0x00000201UL, .UpperTxPduId = 2U },
  { .SoConId = SoAdConf_SoAdSocketConnection_UdpSoCon, .TxPduHeaderId = 0x00000401UL, .UpperTxPduId = 3U },
  { .SoConId = SoAdConf_SoAdSocketConnection_UdpSoCon, .TxPduHeaderId = 0x00000500UL, .UpperTxPduId = 4U },
};

const SoAd_ConfigType SoAd_Config =
{
  .SoCon = SoAd_SoConConfig,             .NumSoCon = SOAD_MAX_SOCON,
  .SocketRoute = SoAd_SocketRouteConfig, .NumSocketRoutes = SOAD_MAX_SOCKET_ROUTES,
  .PduRoute = SoAd_PduRouteConfig,       .NumPduRoutes = SOAD_MAX_PDU_ROUTES,
};
