/*
 * SoAd.c - Socket Adaptor rut gon (IF, UDP + TCP server, PDU header). Bai 12.
 *
 * Trang thai moi socket connection (SoCon):
 *   OFFLINE   : chua mo (chua SoAd_OpenSoCon, hoac chua co IP)
 *   RECONNECT : socket da mo nhung chua biet / chua co ben kia
 *               (UDP remote wildcard: chua nhan goi nao; TCP server: dang listen, chua co client)
 *   ONLINE    : co ben kia: UDP da hoc dia chi, TCP da accept ket noi
 * Chi o ONLINE moi SoAd_IfTransmit duoc.
 *
 * PDU header (SoAdPduHeaderEnable): [PDU ID: 4 byte BE][Length: 4 byte BE][Length byte du lieu]...
 */
#include "SoAd.h"
#include "TcpIp.h"
#include "PduR_SoAd.h"
#include <string.h>

typedef struct
{
  PduIdType txPduId;
  uint16    len;          /* so byte (gom header) cho ACK */
} SoAd_TxQEntryType;

typedef struct
{
  SoAd_SoConModeType mode;
  boolean openReq;
  boolean closeReq;
  boolean closeAbort;
  TcpIp_SocketIdType sock;       /* UDP socket, hoac TCP listen socket */
  TcpIp_SocketIdType conn;       /* TCP: socket ket noi da accept */
  uint32 remoteIp;               /* 0 = chua biet (wildcard) */
  uint16 remotePort;
  uint32 aliveMs;                /* UDP: thoi gian tu goi nhan cuoi */
  uint16 rxLen;                  /* TCP: so byte dang nam trong rxBuf */
  uint8  rxBuf[SOAD_TCP_RX_BUF_LEN];
  SoAd_TxQEntryType txq[SOAD_TCP_TXQ_LEN];
  uint8  txqCount;
  uint32 ackedBytes;             /* TCP: byte da ACK nhung chua du 1 PDU */
} SoAd_SoConType;

static const SoAd_ConfigType *s_cfg = NULL_PTR;
static boolean s_init = FALSE;
static boolean s_ipAssigned = FALSE;
static SoAd_SoConType s_socon[SOAD_MAX_SOCON];
static boolean s_udpConfPending[SOAD_MAX_PDU_ROUTES];
static uint8 s_txBuf[SOAD_PDU_HDR_LEN + SOAD_MAX_PDU_LEN];
static SoAd_SoConModeChgHookType s_modeHook = NULL_PTR;
static SoAd_Lsn_DiagType s_diag;

/* ------------------------------------------------------------------ */
/* Tien ich                                                             */
/* ------------------------------------------------------------------ */

static uint32 SoAd_GetBe32(const uint8 *p)
{
  return ((uint32)p[0] << 24) | ((uint32)p[1] << 16) | ((uint32)p[2] << 8) | (uint32)p[3];
}

static void SoAd_PutBe32(uint8 *p, uint32 v)
{
  p[0] = (uint8)(v >> 24); p[1] = (uint8)(v >> 16); p[2] = (uint8)(v >> 8); p[3] = (uint8)v;
}

Std_ReturnType SoAd_Lsn_DecodeHeader(const uint8 *Buf, uint32 Len, uint32 *PduIdPtr, uint32 *PduLenPtr)
{
  if ((Buf == NULL_PTR) || (PduIdPtr == NULL_PTR) || (PduLenPtr == NULL_PTR) || (Len < SOAD_PDU_HDR_LEN))
  {
    return E_NOT_OK;
  }
  *PduIdPtr  = SoAd_GetBe32(&Buf[0]);
  *PduLenPtr = SoAd_GetBe32(&Buf[4]);
  return E_OK;
}

static void SoAd_SetMode(uint8 id, SoAd_SoConModeType m)
{
  if (s_socon[id].mode != m)
  {
    s_socon[id].mode = m;
    s_diag.mode[id] = m;
    s_diag.modeChanges++;
    if (s_modeHook != NULL_PTR)
    {
      s_modeHook((SoAd_SoConIdType)id, m);            /* SWS: <Up>_SoConModeChg */
    }
  }
  s_diag.remoteIp[id] = s_socon[id].remoteIp;
  s_diag.remotePort[id] = s_socon[id].remotePort;
}

static void SoAd_ClearRemote(uint8 id)
{
  const SoAd_SoConConfigType *c = &s_cfg->SoCon[id];
  s_socon[id].remoteIp = c->RemoteIp;                 /* wildcard = 0 */
  s_socon[id].remotePort = c->RemotePort;
}

/* Bao that bai cho cac PDU TCP dang cho ACK (ket noi mat) */
static void SoAd_FlushTxQ(uint8 id, Std_ReturnType result)
{
  SoAd_SoConType *s = &s_socon[id];
  uint8 i;
  for (i = 0U; i < s->txqCount; i++)
  {
    PduR_SoAdIfTxConfirmation(s_cfg->PduRoute[s->txq[i].txPduId].UpperTxPduId, result);
  }
  s->txqCount = 0U;
  s->ackedBytes = 0U;
}

static void SoAd_CloseSockets(uint8 id, boolean abort)
{
  SoAd_SoConType *s = &s_socon[id];
  if (s->conn != TCPIP_SOCKETID_INVALID)
  {
    (void)TcpIp_Close(s->conn, abort);
    s->conn = TCPIP_SOCKETID_INVALID;
  }
  if (s->sock != TCPIP_SOCKETID_INVALID)
  {
    (void)TcpIp_Close(s->sock, abort);
    s->sock = TCPIP_SOCKETID_INVALID;
  }
  SoAd_FlushTxQ(id, E_NOT_OK);
  s->rxLen = 0U;
  SoAd_ClearRemote(id);
}

/* Mo socket cho SoCon: UDP bind, TCP bind + listen */
static boolean SoAd_OpenSockets(uint8 id)
{
  const SoAd_SoConConfigType *c = &s_cfg->SoCon[id];
  SoAd_SoConType *s = &s_socon[id];
  uint16 port = c->LocalPort;

  if (TcpIp_SoAdGetSocket(TCPIP_AF_INET, c->Protocol, &s->sock) != E_OK)
  {
    s->sock = TCPIP_SOCKETID_INVALID;
    return FALSE;
  }
  if (TcpIp_Bind(s->sock, TCPIP_LOCAL_ADDR_ID, &port) != E_OK)
  {
    SoAd_CloseSockets(id, TRUE);
    return FALSE;
  }
  if ((c->Protocol == TCPIP_IPPROTO_TCP) && (TcpIp_TcpListen(s->sock, 1U) != E_OK))
  {
    SoAd_CloseSockets(id, TRUE);
    return FALSE;
  }
  SoAd_ClearRemote(id);
  s->aliveMs = 0U;
  s->rxLen = 0U;
  return TRUE;
}

static sint16 SoAd_FindByUdpSock(TcpIp_SocketIdType sock)
{
  uint8 i;
  for (i = 0U; i < s_cfg->NumSoCon; i++)
  {
    if ((s_cfg->SoCon[i].Protocol == TCPIP_IPPROTO_UDP) && (s_socon[i].sock == sock)) { return (sint16)i; }
  }
  return -1;
}

static sint16 SoAd_FindByConn(TcpIp_SocketIdType sock)
{
  uint8 i;
  for (i = 0U; i < s_cfg->NumSoCon; i++)
  {
    if ((s_socon[i].conn != TCPIP_SOCKETID_INVALID) && (s_socon[i].conn == sock)) { return (sint16)i; }
  }
  return -1;
}

static sint16 SoAd_FindByListen(TcpIp_SocketIdType sock)
{
  uint8 i;
  for (i = 0U; i < s_cfg->NumSoCon; i++)
  {
    if ((s_cfg->SoCon[i].Protocol == TCPIP_IPPROTO_TCP) && (s_socon[i].sock == sock)) { return (sint16)i; }
  }
  return -1;
}

/* Giao 1 PDU cho PduR theo SoAdSocketRoute (SoCon, header ID) */
static void SoAd_DeliverPdu(uint8 id, uint32 hdrId, const uint8 *data, uint32 len)
{
  uint8 r;
  for (r = 0U; r < s_cfg->NumSocketRoutes; r++)
  {
    const SoAd_SocketRouteConfigType *sr = &s_cfg->SocketRoute[r];
    if ((sr->SoConId == id) && ((s_cfg->SoCon[id].PduHeaderEnable == FALSE) || (sr->RxPduHeaderId == hdrId)))
    {
      PduInfoType info;
      info.SduDataPtr = (uint8 *)(uintptr_t)data;      /* PduR/Com chi doc */
      info.MetaDataPtr = NULL_PTR;
      info.SduLength = (PduLengthType)len;
      s_diag.rxPdus++;
      s_diag.lastRxHeaderId = hdrId;
      s_diag.lastRxLen = len;
      PduR_SoAdIfRxIndication(sr->RxPduId, &info);
      return;
    }
  }
  s_diag.rxUnknownId++;                               /* SWS: bo PDU co header ID khong cau hinh */
  s_diag.lastRxHeaderId = hdrId;
}

/* Tach cac PDU trong buf. Tra so byte da tieu thu (TCP: phan con lai cho them du lieu) */
static uint32 SoAd_ParsePdus(uint8 id, const uint8 *buf, uint32 len, boolean isUdp)
{
  uint32 pos = 0U;

  if (s_cfg->SoCon[id].PduHeaderEnable == FALSE)
  {
    SoAd_DeliverPdu(id, 0U, buf, len);                /* khong header: ca khoi la 1 PDU */
    return len;
  }
  while ((len - pos) >= SOAD_PDU_HDR_LEN)
  {
    uint32 hid = 0U, plen = 0U;
    (void)SoAd_Lsn_DecodeHeader(&buf[pos], len - pos, &hid, &plen);
    if (plen > SOAD_MAX_PDU_LEN)
    {
      s_diag.rxHdrErrors++;                           /* do dai vo ly: bo het phan con lai */
      return len;
    }
    if ((len - pos - SOAD_PDU_HDR_LEN) < plen)
    {
      if (isUdp == TRUE)
      {
        s_diag.rxHdrErrors++;                         /* UDP: PDU bi cat -> bo phan con lai */
        return len;
      }
      break;                                          /* TCP: cho them byte */
    }
    SoAd_DeliverPdu(id, hid, &buf[pos + SOAD_PDU_HDR_LEN], plen);
    pos += SOAD_PDU_HDR_LEN + plen;
  }
  if ((isUdp == TRUE) && (pos < len))
  {
    s_diag.rxHdrErrors++;                             /* UDP: con le < 8 byte */
    return len;
  }
  return pos;
}

/* ------------------------------------------------------------------ */
/* API                                                                  */
/* ------------------------------------------------------------------ */

void SoAd_Init(const SoAd_ConfigType *SoAdConfigPtr)
{
  uint8 i;

  if ((SoAdConfigPtr == NULL_PTR) || (SoAdConfigPtr->NumSoCon > SOAD_MAX_SOCON) ||
      (SoAdConfigPtr->NumPduRoutes > SOAD_MAX_PDU_ROUTES))
  {
    return;
  }
  s_cfg = SoAdConfigPtr;
  memset(s_socon, 0, sizeof(s_socon));
  memset(s_udpConfPending, 0, sizeof(s_udpConfPending));
  memset(&s_diag, 0, sizeof(s_diag));
  for (i = 0U; i < SOAD_MAX_SOCON; i++)
  {
    s_socon[i].mode = SOAD_SOCON_OFFLINE;
    s_socon[i].sock = TCPIP_SOCKETID_INVALID;
    s_socon[i].conn = TCPIP_SOCKETID_INVALID;
    s_diag.mode[i] = SOAD_SOCON_OFFLINE;
  }
  for (i = 0U; i < s_cfg->NumSoCon; i++)
  {
    s_socon[i].openReq = s_cfg->SoCon[i].AutomaticSetup;
    SoAd_ClearRemote(i);
  }
  s_ipAssigned = FALSE;   /* TcpIp se bao qua SoAd_LocalIpAddrAssignmentChg khi ONLINE */
  s_init = TRUE;
}

void SoAd_SetSoConModeChgHook(SoAd_SoConModeChgHookType Hook)
{
  s_modeHook = Hook;
}

Std_ReturnType SoAd_OpenSoCon(SoAd_SoConIdType SoConId)
{
  if ((s_init != TRUE) || (SoConId >= s_cfg->NumSoCon) || (s_cfg->SoCon[SoConId].AutomaticSetup == TRUE))
  {
    return E_NOT_OK;                                  /* SWS: khong dung Open/Close voi SoCon tu dong */
  }
  s_socon[SoConId].openReq = TRUE;                    /* mo that su trong SoAd_MainFunction */
  s_socon[SoConId].closeReq = FALSE;
  return E_OK;
}

Std_ReturnType SoAd_CloseSoCon(SoAd_SoConIdType SoConId, boolean abort)
{
  if ((s_init != TRUE) || (SoConId >= s_cfg->NumSoCon) || (s_cfg->SoCon[SoConId].AutomaticSetup == TRUE))
  {
    return E_NOT_OK;
  }
  s_socon[SoConId].openReq = FALSE;
  s_socon[SoConId].closeReq = TRUE;
  s_socon[SoConId].closeAbort = abort;
  return E_OK;
}

void SoAd_GetSoConMode(SoAd_SoConIdType SoConId, SoAd_SoConModeType *ModePtr)
{
  if ((s_init != TRUE) || (SoConId >= s_cfg->NumSoCon) || (ModePtr == NULL_PTR))
  {
    return;
  }
  *ModePtr = s_socon[SoConId].mode;
}

Std_ReturnType SoAd_GetRemoteAddr(SoAd_SoConIdType SoConId, TcpIp_SockAddrType *IpAddrPtr)
{
  TcpIp_SockAddrInetType *a = (TcpIp_SockAddrInetType *)IpAddrPtr;
  if ((s_init != TRUE) || (SoConId >= s_cfg->NumSoCon) || (a == NULL_PTR) || (s_socon[SoConId].remoteIp == 0U))
  {
    return E_NOT_OK;
  }
  a->domain = TCPIP_AF_INET;
  a->port = s_socon[SoConId].remotePort;
  a->addr[0] = s_socon[SoConId].remoteIp;
  return E_OK;
}

Std_ReturnType SoAd_IfTransmit(PduIdType TxPduId, const PduInfoType *PduInfoPtr)
{
  const SoAd_PduRouteConfigType *pr;
  SoAd_SoConType *s;
  uint8 id;
  uint16 total;
  Std_ReturnType r;

  if ((s_init != TRUE) || (TxPduId >= s_cfg->NumPduRoutes) || (PduInfoPtr == NULL_PTR) ||
      ((PduInfoPtr->SduDataPtr == NULL_PTR) && (PduInfoPtr->SduLength != 0U)) ||
      (PduInfoPtr->SduLength > SOAD_MAX_PDU_LEN))
  {
    s_diag.txFailed++;
    return E_NOT_OK;
  }
  pr = &s_cfg->PduRoute[TxPduId];
  id = pr->SoConId;
  s = &s_socon[id];
  if (s->mode != SOAD_SOCON_ONLINE)
  {
    s_diag.txFailed++;
    return E_NOT_OK;
  }

  /* Dung header + du lieu trong 1 buffer lien tuc */
  total = 0U;
  if (s_cfg->SoCon[id].PduHeaderEnable == TRUE)
  {
    SoAd_PutBe32(&s_txBuf[0], pr->TxPduHeaderId);
    SoAd_PutBe32(&s_txBuf[4], PduInfoPtr->SduLength);
    total = SOAD_PDU_HDR_LEN;
  }
  if (PduInfoPtr->SduLength > 0U)
  {
    memcpy(&s_txBuf[total], PduInfoPtr->SduDataPtr, PduInfoPtr->SduLength);
  }
  total = (uint16)(total + PduInfoPtr->SduLength);

  if (s_cfg->SoCon[id].Protocol == TCPIP_IPPROTO_UDP)
  {
    TcpIp_SockAddrInetType ra;
    ra.domain = TCPIP_AF_INET;
    ra.port = s->remotePort;
    ra.addr[0] = s->remoteIp;
    r = TcpIp_UdpTransmit(s->sock, s_txBuf, (const TcpIp_SockAddrType *)&ra, total);
    if (r == E_OK) { s_udpConfPending[TxPduId] = TRUE; }
  }
  else
  {
    if (s->txqCount >= SOAD_TCP_TXQ_LEN)
    {
      r = E_NOT_OK;                                   /* qua nhieu PDU chua ACK */
    }
    else
    {
      r = TcpIp_TcpTransmit(s->conn, s_txBuf, total, TRUE);
      if (r == E_OK)
      {
        s->txq[s->txqCount].txPduId = TxPduId;
        s->txq[s->txqCount].len = total;
        s->txqCount++;
      }
    }
  }
  if (r == E_OK) { s_diag.txPdus++; } else { s_diag.txFailed++; }
  return r;
}

void SoAd_MainFunction(void)
{
  uint8 i;

  if (s_init != TRUE)
  {
    return;
  }
  for (i = 0U; i < s_cfg->NumSoCon; i++)
  {
    const SoAd_SoConConfigType *c = &s_cfg->SoCon[i];
    SoAd_SoConType *s = &s_socon[i];

    if (s->closeReq == TRUE)
    {
      s->closeReq = FALSE;
      SoAd_CloseSockets(i, s->closeAbort);
      SoAd_SetMode(i, SOAD_SOCON_OFFLINE);
    }
    if ((s_ipAssigned == FALSE) && (s->mode != SOAD_SOCON_OFFLINE))
    {
      SoAd_CloseSockets(i, TRUE);                     /* mat IP: dong, giu openReq de mo lai sau */
      SoAd_SetMode(i, SOAD_SOCON_OFFLINE);
    }
    if ((s->openReq == TRUE) && (s_ipAssigned == TRUE) && (s->mode == SOAD_SOCON_OFFLINE))
    {
      if (SoAd_OpenSockets(i) == TRUE)
      {
        /* UDP voi remote cau hinh day du thi ONLINE ngay; con lai cho ben kia */
        boolean fixed = ((c->Protocol == TCPIP_IPPROTO_UDP) && (c->RemoteIp != 0U) && (c->RemotePort != 0U)) ? TRUE : FALSE;
        SoAd_SetMode(i, fixed ? SOAD_SOCON_ONLINE : SOAD_SOCON_RECONNECT);
      }
    }
    /* UDP alive supervision: chi khi remote la wildcard va da hoc duoc dia chi */
    if ((c->Protocol == TCPIP_IPPROTO_UDP) && (c->RemoteIp == 0U) && (c->UdpAliveTimeoutMs != 0U) &&
        (s->mode == SOAD_SOCON_ONLINE))
    {
      s->aliveMs += SOAD_MAIN_FUNCTION_PERIOD_MS;
      if (s->aliveMs >= c->UdpAliveTimeoutMs)
      {
        SoAd_ClearRemote(i);
        SoAd_SetMode(i, SOAD_SOCON_RECONNECT);
      }
    }
  }

  /* UDP: TxConfirmation cho cac PDU da trao TcpIp o chu ky truoc */
  for (i = 0U; i < s_cfg->NumPduRoutes; i++)
  {
    if (s_udpConfPending[i] == TRUE)
    {
      s_udpConfPending[i] = FALSE;
      s_diag.txConfirmed++;
      PduR_SoAdIfTxConfirmation(s_cfg->PduRoute[i].UpperTxPduId, E_OK);
    }
  }
}

/* ------------------------------------------------------------------ */
/* Callback tu TcpIp                                                     */
/* ------------------------------------------------------------------ */

void SoAd_RxIndication(TcpIp_SocketIdType SocketId, const TcpIp_SockAddrType *RemoteAddrPtr,
                       const uint8 *BufPtr, uint16 Length)
{
  const TcpIp_SockAddrInetType *ra = (const TcpIp_SockAddrInetType *)RemoteAddrPtr;
  sint16 id;

  if ((s_init != TRUE) || (BufPtr == NULL_PTR) || (ra == NULL_PTR))
  {
    return;
  }

  id = SoAd_FindByUdpSock(SocketId);
  if (id >= 0)
  {
    SoAd_SoConType *s = &s_socon[id];
    if (s->mode == SOAD_SOCON_RECONNECT)
    {
      /* Remote wildcard: hoc dia chi ben gui, SoCon len ONLINE (SWS: message acceptance) */
      s->remoteIp = ra->addr[0];
      s->remotePort = ra->port;
      SoAd_SetMode((uint8)id, SOAD_SOCON_ONLINE);
    }
    else if ((s->mode == SOAD_SOCON_ONLINE) && ((s->remoteIp != ra->addr[0]) || (s->remotePort != ra->port)))
    {
      s_diag.rxFilterDrop++;                          /* khong phai "nguoi quen": bo */
      return;
    }
    else if (s->mode != SOAD_SOCON_ONLINE)
    {
      return;
    }
    else
    {
      /* dung remote */
    }
    s->aliveMs = 0U;
    (void)SoAd_ParsePdus((uint8)id, BufPtr, Length, TRUE);
    return;
  }

  id = SoAd_FindByConn(SocketId);
  if (id >= 0)
  {
    SoAd_SoConType *s = &s_socon[id];
    uint32 used;
    s_diag.rxTcpSegments++;
    (void)TcpIp_TcpReceived(SocketId, Length);        /* da chep vao bo dem cua SoAd */
    if ((uint32)s->rxLen + Length > SOAD_TCP_RX_BUF_LEN)
    {
      s_diag.rxHdrErrors++;                           /* tran bo dem: bo het (dong bo lai tu dau) */
      s->rxLen = 0U;
      return;
    }
    memcpy(&s->rxBuf[s->rxLen], BufPtr, Length);
    s->rxLen = (uint16)(s->rxLen + Length);
    used = SoAd_ParsePdus((uint8)id, s->rxBuf, s->rxLen, FALSE);
    if ((used > 0U) && (used <= s->rxLen))
    {
      memmove(&s->rxBuf[0], &s->rxBuf[used], s->rxLen - used);
      s->rxLen = (uint16)(s->rxLen - used);
    }
  }
}

Std_ReturnType SoAd_TcpAccepted(TcpIp_SocketIdType SocketId, TcpIp_SocketIdType SocketIdConnected,
                                const TcpIp_SockAddrType *RemoteAddrPtr)
{
  const TcpIp_SockAddrInetType *ra = (const TcpIp_SockAddrInetType *)RemoteAddrPtr;
  sint16 id;

  if ((s_init != TRUE) || (ra == NULL_PTR))
  {
    return E_NOT_OK;
  }
  id = SoAd_FindByListen(SocketId);
  if ((id < 0) || (s_socon[id].mode != SOAD_SOCON_RECONNECT) || (s_socon[id].conn != TCPIP_SOCKETID_INVALID))
  {
    return E_NOT_OK;                                  /* SoCon da co client: tu choi client thu hai */
  }
  s_socon[id].conn = SocketIdConnected;
  s_socon[id].remoteIp = ra->addr[0];
  s_socon[id].remotePort = ra->port;
  s_socon[id].rxLen = 0U;
  s_socon[id].txqCount = 0U;
  s_socon[id].ackedBytes = 0U;
  SoAd_SetMode((uint8)id, SOAD_SOCON_ONLINE);
  return E_OK;
}

void SoAd_TcpIpEvent(TcpIp_SocketIdType SocketId, TcpIp_EventType Event)
{
  sint16 id;

  if (s_init != TRUE)
  {
    return;
  }
  id = SoAd_FindByConn(SocketId);
  if (id < 0)
  {
    return;                                           /* socket da duoc SoAd bo (vi du CLOSED sau FIN) */
  }
  if (Event == TCPIP_TCP_FIN_RECEIVED)
  {
    (void)TcpIp_Close(SocketId, FALSE);               /* dong chieu gui cua minh */
  }
  /* FIN, RESET, CLOSED: ket noi het, quay ve listen */
  s_socon[id].conn = TCPIP_SOCKETID_INVALID;
  SoAd_FlushTxQ((uint8)id, E_NOT_OK);
  s_socon[id].rxLen = 0U;
  SoAd_ClearRemote((uint8)id);
  if (s_socon[id].mode == SOAD_SOCON_ONLINE)
  {
    SoAd_SetMode((uint8)id, SOAD_SOCON_RECONNECT);
  }
}

void SoAd_TxConfirmation(TcpIp_SocketIdType SocketId, uint16 Length)
{
  SoAd_SoConType *s;
  sint16 id;

  if (s_init != TRUE)
  {
    return;
  }
  id = SoAd_FindByConn(SocketId);
  if (id < 0)
  {
    return;
  }
  s = &s_socon[id];
  s->ackedBytes += Length;
  /* Moi PDU duoc xac nhan khi tat ca byte cua no (ke ca header) da duoc ACK */
  while ((s->txqCount > 0U) && (s->ackedBytes >= s->txq[0].len))
  {
    PduIdType tx = s->txq[0].txPduId;
    s->ackedBytes -= s->txq[0].len;
    s->txqCount--;
    memmove(&s->txq[0], &s->txq[1], (uint32)s->txqCount * sizeof(s->txq[0]));
    s_diag.txConfirmed++;
    PduR_SoAdIfTxConfirmation(s_cfg->PduRoute[tx].UpperTxPduId, E_OK);
  }
}

void SoAd_LocalIpAddrAssignmentChg(TcpIp_LocalAddrIdType IpAddrId, TcpIp_IpAddrStateType State)
{
  (void)IpAddrId;
  if (s_init != TRUE)
  {
    return;                                           /* bai 10, 11: SoAd chua chay */
  }
  s_ipAssigned = (State == TCPIP_IPADDR_STATE_ASSIGNED) ? TRUE : FALSE;
}

const SoAd_Lsn_DiagType *SoAd_Lsn_GetDiag(void)
{
  return &s_diag;
}
