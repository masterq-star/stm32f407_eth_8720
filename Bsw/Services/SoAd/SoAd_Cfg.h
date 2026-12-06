/*
 * SoAd_Cfg.h - Cau hinh tinh cua SoAd (thay cho file sinh tu cong cu). Bai 12.
 *
 * Doi chieu ECUC (SWS SoAd R4.x, ten co the khac chut it):
 *   SoAdSocketConnectionGroup + SoAdSocketConnection -> SoAd_SoConConfigType
 *     (SoAdSocketLocalPort, SoAdSocketProtocol UDP/TCP, SoAdSocketTcpInitiate,
 *      SoAdSocketRemoteAddress (co the "wildcard"), SoAdPduHeaderEnable,
 *      SoAdSocketUdpAliveSupervisionTimeout, SoAdSocketAutomaticSoConSetup)
 *   SoAdSocketRoute + SoAdSocketRouteDest (SoAdRxPduHeaderId -> PduR Rx PDU) -> SoAd_SocketRouteConfigType
 *   SoAdPduRoute + SoAdPduRouteDest (SoAdTxPduId -> SoCon, SoAdTxPduHeaderId) -> SoAd_PduRouteConfigType
 */
#ifndef SOAD_CFG_H
#define SOAD_CFG_H

#include "ComStack_Types.h"
#include "TcpIp_GeneralTypes.h"

#define SOAD_MAIN_FUNCTION_PERIOD_MS   10U     /* BswStack goi SoAd_MainFunction moi 10 ms */
#define SOAD_PDU_HDR_LEN               8U      /* 4 byte PDU ID + 4 byte do dai, big endian */
#define SOAD_MAX_PDU_LEN               256U    /* PDU lon nhat (khong gom header) */
#define SOAD_TCP_RX_BUF_LEN            512U    /* bo dem gom dong byte TCP thanh PDU */
#define SOAD_TCP_TXQ_LEN               4U      /* so PDU TCP cho ACK de bao TxConfirmation */

/* ---------- Socket connection ---------- */
#define SOAD_MAX_SOCON                 2U
#define SoAdConf_SoAdSocketConnection_UdpSoCon   0U   /* UDP, cong 50012, remote wildcard */
#define SoAdConf_SoAdSocketConnection_TcpSoCon   1U   /* TCP server, cong 50013 */

typedef struct
{
  TcpIp_ProtocolType Protocol;
  uint16  LocalPort;
  uint32  RemoteIp;            /* 0 = wildcard (chap nhan bat ky ai, hoc dia chi tu goi dau tien) */
  uint16  RemotePort;          /* 0 = wildcard */
  boolean TcpInitiate;         /* FALSE = TCP server (listen). Ban nay chi ho tro FALSE */
  boolean PduHeaderEnable;     /* TRUE: moi PDU co header 8 byte; FALSE: ca datagram = 1 PDU */
  uint32  UdpAliveTimeoutMs;   /* UDP wildcard: khong nhan gi trong khoang nay -> quen remote (0 = tat) */
  boolean AutomaticSetup;      /* TRUE: SoAd tu mo khi co IP; FALSE: cho SoAd_OpenSoCon */
} SoAd_SoConConfigType;

/* ---------- Duong nhan: (SoCon, Header ID) -> PDU Rx cua PduR ---------- */
#define SOAD_MAX_SOCKET_ROUTES         4U
typedef struct
{
  uint8     SoConId;
  uint32    RxPduHeaderId;
  PduIdType RxPduId;           /* chi so PDU ma PduR_SoAdIfRxIndication nhan */
} SoAd_SocketRouteConfigType;

/* ---------- Duong gui: SoAd TxPduId -> (SoCon, Header ID) ---------- */
#define SOAD_MAX_PDU_ROUTES            5U
#define SoAdConf_SoAdPduRoute_UdpEcho    0U   /* UDP, header 0x101 */
#define SoAdConf_SoAdPduRoute_TcpEcho    1U   /* TCP, header 0x301 */
#define SoAdConf_SoAdPduRoute_TcpGw      2U   /* TCP, header 0x201 (gateway UDP -> TCP) */
#define SoAdConf_SoAdPduRoute_UdpGw      3U   /* UDP, header 0x401 (gateway TCP -> UDP) */
#define SoAdConf_SoAdPduRoute_UdpStatus  4U   /* UDP, header 0x500 (trang thai do ung dung gui) */
typedef struct
{
  uint8     SoConId;
  uint32    TxPduHeaderId;
  PduIdType UpperTxPduId;      /* chi so ma SoAd dua lai cho PduR_SoAdIfTxConfirmation */
} SoAd_PduRouteConfigType;

typedef struct
{
  const SoAd_SoConConfigType       *SoCon;
  uint8                             NumSoCon;
  const SoAd_SocketRouteConfigType *SocketRoute;
  uint8                             NumSocketRoutes;
  const SoAd_PduRouteConfigType    *PduRoute;
  uint8                             NumPduRoutes;
} SoAd_ConfigType;

extern const SoAd_ConfigType SoAd_Config;

#endif /* SOAD_CFG_H */
