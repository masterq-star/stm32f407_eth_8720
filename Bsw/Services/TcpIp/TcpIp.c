/*
 * TcpIp.c - Lop TcpIp boc lwIP de chay tren EthIf. Bai 10, 11, 12.
 *
 * Duong gui:  lwIP (etharp/ip) -> gnetif.linkoutput = TcpIp_LinkOutput
 *             -> doc 14 byte header trong pbuf (MAC dich, EtherType)
 *             -> EthIf_ProvideTxBuffer -> chep payload (pbuf chuoi) -> EthIf_Transmit
 * Duong nhan: EthIf_RxIndication -> TcpIp_RxIndication (owner 0x0800, 0x0806)
 *             -> pbuf_alloc(PBUF_RAW, PBUF_POOL) -> dung lai header + payload -> gnetif.input
 * Thoi gian:  TcpIp_MainFunction -> sys_check_timeouts() (ARP, DHCP, TCP timer...).
 *             MX_LWIP_Process KHONG con chay sau App_SetNetworkStackRunning(false).
 * Che do:     TcpIp_RequestComMode bat/tat netif link (netif_set_link_up/down), xin/tra IP (DHCP),
 *             roi bao EthSM_TcpIpModeIndication tu TcpIp_MainFunction.
 */
#include "TcpIp.h"
#include "EthIf.h"
#include "EthSM_Cbk.h"
#include "SoAd_Cbk.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "lwip/tcp.h"
#include "lwip/dhcp.h"
#include "lwip/timeouts.h"
#include "lwip/ip_addr.h"
#include <string.h>

extern struct netif gnetif;   /* CubeMX: LWIP/App/lwip.c */

const TcpIp_ConfigType TcpIp_Config = { .EthIfCtrlIdx = 0U, .UseDhcp = TRUE };

#define TCPIP_SOCK_FREE        0U
#define TCPIP_SOCK_UDP         1U
#define TCPIP_SOCK_TCP_NEW     2U   /* tcp_new, chua listen */
#define TCPIP_SOCK_TCP_LISTEN  3U
#define TCPIP_SOCK_TCP_CONN    4U   /* ket noi da accept */

typedef struct
{
  uint8 kind;
  uint8 closeReq;   /* TCP_CONN: dong tre trong MainFunction */
  uint8 abortReq;
  void *pcb;
} TcpIp_SockType;

static const TcpIp_ConfigType *s_cfg = NULL_PTR;
static boolean s_init = FALSE;
static struct netif *s_netif = NULL_PTR;
static netif_linkoutput_fn s_oldLinkOutput = NULL;
static TcpIp_StateType s_state = TCPIP_STATE_OFFLINE;
static boolean s_indPending = FALSE;
static boolean s_ipReported = FALSE;
static boolean s_dhcpStopped = FALSE;
static TcpIp_SockType s_sock[TCPIP_MAX_SOCKETS];
static uint8 s_udpTmp[TCPIP_UDP_RX_TMP_LEN];
static TcpIp_Lsn_DiagType s_diag;

#define SOCK_ARG(id)    ((void *)(uintptr_t)((uint32)(id) + 1U))
#define ARG_SOCK(a)     ((TcpIp_SocketIdType)((uint32)(uintptr_t)(a) - 1U))

/* ------------------------------------------------------------------ */
/* Duong frame: lwIP <-> EthIf                                          */
/* ------------------------------------------------------------------ */

static err_t TcpIp_LinkOutput(struct netif *netif, struct pbuf *p)
{
  uint8 hdr[14];
  Eth_FrameType ft;
  Eth_BufIdxType idx = 0U;
  uint8 *buf = NULL_PTR;
  uint16 payLen, len;
  BufReq_ReturnType r;
  (void)netif;

  if ((p == NULL) || (p->tot_len < 14U) || (pbuf_copy_partial(p, hdr, 14U, 0U) != 14U))
  {
    s_diag.txErrors++;
    return ERR_ARG;
  }
  ft = (Eth_FrameType)(((uint16)hdr[12] << 8) | hdr[13]);
  payLen = (uint16)(p->tot_len - 14U);

  len = payLen;
  r = EthIf_ProvideTxBuffer(s_cfg->EthIfCtrlIdx, ft, 0U, &idx, &buf, &len);
  if (r == BUFREQ_E_BUSY)
  {
    /* DON GIAN HOA: giai phong buffer da gui xong roi thu lai 1 lan. TcpIp AUTOSAR that se bao
     * loi va de tang tren gui lai sau. 4 buffer Tx thuong la du cho bai hoc. */
    EthIf_MainFunctionTx();
    len = payLen;
    r = EthIf_ProvideTxBuffer(s_cfg->EthIfCtrlIdx, ft, 0U, &idx, &buf, &len);
  }
  if (r != BUFREQ_OK)
  {
    if (r == BUFREQ_E_BUSY) { s_diag.txBusy++; return ERR_MEM; }
    s_diag.txErrors++;
    return ERR_IF;
  }

  /* Chep payload (bo 14 byte header) tu chuoi pbuf vao buffer cua Eth */
  if (pbuf_copy_partial(p, buf, payLen, 14U) != payLen)
  {
    (void)EthIf_Transmit(s_cfg->EthIfCtrlIdx, idx, ft, FALSE, 0U, &hdr[0]);
    s_diag.txErrors++;
    return ERR_BUF;
  }
  if (EthIf_Transmit(s_cfg->EthIfCtrlIdx, idx, ft, FALSE, payLen, &hdr[0]) != E_OK)
  {
    (void)EthIf_Transmit(s_cfg->EthIfCtrlIdx, idx, ft, FALSE, 0U, &hdr[0]);   /* tra buffer */
    s_diag.txErrors++;
    return ERR_IF;
  }
  s_diag.txFrames++;
  return ERR_OK;
}

void TcpIp_RxIndication(uint8 CtrlIdx, Eth_FrameType FrameType, boolean IsBroadcast,
                        const uint8 *PhysAddrPtr, const uint8 *DataPtr, uint16 LenByte)
{
  uint8 hdr[14];
  struct pbuf *p;

  if ((s_init != TRUE) || (CtrlIdx != s_cfg->EthIfCtrlIdx) || (s_state == TCPIP_STATE_OFFLINE))
  {
    s_diag.rxDropped++;
    return;
  }
  /* Dung lai header Ethernet cho lwIP (ethernet_input can no). EthIf khong dua MAC dich:
   * broadcast -> FF..FF, con lai -> MAC cua minh (multicast mat co "multicast", lwIP van xu ly
   * theo dia chi IP). */
  if (IsBroadcast == TRUE) { memset(&hdr[0], 0xFF, 6U); }
  else                     { memcpy(&hdr[0], s_netif->hwaddr, 6U); }
  memcpy(&hdr[6], PhysAddrPtr, 6U);
  hdr[12] = (uint8)(FrameType >> 8);
  hdr[13] = (uint8)(FrameType & 0xFFU);

  p = pbuf_alloc(PBUF_RAW, (u16_t)(LenByte + 14U), PBUF_POOL);
  if (p == NULL)
  {
    s_diag.rxDropped++;                               /* het PBUF_POOL */
    return;
  }
  (void)pbuf_take_at(p, hdr, 14U, 0U);
  (void)pbuf_take_at(p, DataPtr, LenByte, 14U);       /* DataPtr chi hop le trong ham nay: phai chep */
  if (s_netif->input(p, s_netif) != ERR_OK)
  {
    pbuf_free(p);
    s_diag.rxDropped++;
    return;
  }
  s_diag.rxFrames++;
}

/* ------------------------------------------------------------------ */
/* Khoi tao, che do                                                     */
/* ------------------------------------------------------------------ */

void TcpIp_Init(const TcpIp_ConfigType *ConfigPtr)
{
  if (ConfigPtr == NULL_PTR)
  {
    return;
  }
  s_cfg = ConfigPtr;
  s_netif = &gnetif;
  memset(s_sock, 0, sizeof(s_sock));
  memset(&s_diag, 0, sizeof(s_diag));

  /* Chuyen duong gui cua lwIP sang EthIf. (Neu goi Init lan 2 thi khong ghi de con tro cu.) */
  if (s_netif->linkoutput != TcpIp_LinkOutput)
  {
    s_oldLinkOutput = s_netif->linkoutput;
  }
  s_netif->linkoutput = TcpIp_LinkOutput;

  /* Bat dau o OFFLINE: link netif xuong cho toi khi duoc yeu cau ONLINE.
   * IP cu (DHCP luc chay CubeMX) van con: ONLINE lan dau se co IP ngay. */
  netif_set_link_down(s_netif);
  s_state = TCPIP_STATE_OFFLINE;
  s_indPending = FALSE;
  s_ipReported = FALSE;
  s_dhcpStopped = FALSE;
  s_diag.state = s_state;
  s_init = TRUE;
}

static boolean TcpIp_HasIp(void)
{
  return (ip4_addr_get_u32(netif_ip4_addr(s_netif)) != 0U) ? TRUE : FALSE;
}

static void TcpIp_ReportIp(boolean assigned)
{
  if (assigned != s_ipReported)
  {
    s_ipReported = assigned;
    SoAd_LocalIpAddrAssignmentChg(TCPIP_LOCAL_ADDR_ID,
                                  assigned ? TCPIP_IPADDR_STATE_ASSIGNED : TCPIP_IPADDR_STATE_UNASSIGNED);
  }
}

Std_ReturnType TcpIp_RequestComMode(uint8 CtrlIdx, TcpIp_StateType State)
{
  if ((s_init != TRUE) || (CtrlIdx != s_cfg->EthIfCtrlIdx))
  {
    return E_NOT_OK;
  }
  s_diag.modeRequests++;
  switch (State)
  {
    case TCPIP_STATE_ONLINE:
      if ((s_state != TCPIP_STATE_ONLINE) && (s_state != TCPIP_STATE_STARTUP))
      {
        netif_set_link_up(s_netif);                   /* lwIP: DHCP dang chay thi xin lai IP (REBOOT) */
        if ((s_cfg->UseDhcp == TRUE) && (s_dhcpStopped == TRUE))
        {
          (void)dhcp_start(s_netif);                  /* da tra IP luc OFFLINE: xin moi (DISCOVER) */
          s_dhcpStopped = FALSE;
        }
        s_state = TCPIP_STATE_STARTUP;                /* MainFunction len ONLINE khi co IP */
      }
      break;
    case TCPIP_STATE_ONHOLD:
      netif_set_link_down(s_netif);                   /* giu IP va socket */
      s_state = TCPIP_STATE_ONHOLD;
      break;
    case TCPIP_STATE_OFFLINE:
      if (s_state != TCPIP_STATE_OFFLINE)
      {
        if ((s_cfg->UseDhcp == TRUE) && (s_dhcpStopped == FALSE))
        {
          dhcp_release_and_stop(s_netif);             /* gui DHCPRELEASE, xoa IP -> lwIP huy ket noi TCP */
          s_dhcpStopped = TRUE;
        }
        netif_set_link_down(s_netif);
        TcpIp_ReportIp(FALSE);                        /* SoAd dong socket */
        s_state = TCPIP_STATE_OFFLINE;
      }
      break;
    default:
      return E_NOT_OK;
  }
  s_diag.state = s_state;
  s_indPending = TRUE;                                /* luon bao lai, ke ca khi da o trang thai do */
  return E_OK;
}

static void TcpIp_DeferredClose(void)
{
  TcpIp_SocketIdType id;

  for (id = 0U; id < TCPIP_MAX_SOCKETS; id++)
  {
    TcpIp_SockType *s = &s_sock[id];
    if ((s->kind == TCPIP_SOCK_TCP_CONN) && ((s->closeReq != 0U) || (s->abortReq != 0U)))
    {
      struct tcp_pcb *pcb = (struct tcp_pcb *)s->pcb;
      if (pcb != NULL)
      {
        tcp_arg(pcb, NULL);
        tcp_recv(pcb, NULL);
        tcp_sent(pcb, NULL);
        tcp_err(pcb, NULL);
        if (s->abortReq != 0U)
        {
          tcp_abort(pcb);
        }
        else if (tcp_close(pcb) != ERR_OK)
        {
          tcp_abort(pcb);                             /* het bo nho de gui FIN: huy luon */
        }
        else
        {
          /* FIN da xep hang, lwIP tu giai phong pcb khi xong */
        }
      }
      memset(s, 0, sizeof(*s));
      SoAd_TcpIpEvent(id, TCPIP_TCP_CLOSED);
    }
  }
}

void TcpIp_MainFunction(void)
{
  uint8 i;
  boolean ip;

  if (s_init != TRUE)
  {
    return;
  }
  sys_check_timeouts();                               /* thay phan timer cua MX_LWIP_Process */
  TcpIp_DeferredClose();

  ip = TcpIp_HasIp();
  if ((s_state == TCPIP_STATE_STARTUP) && (ip == TRUE))
  {
    s_state = TCPIP_STATE_ONLINE;
    s_indPending = TRUE;
  }
  else if ((s_state == TCPIP_STATE_ONLINE) && (ip == FALSE))
  {
    s_state = TCPIP_STATE_STARTUP;                    /* mat IP (DHCP het han...) */
    s_indPending = TRUE;
  }
  else
  {
    /* khong doi */
  }
  if ((s_state == TCPIP_STATE_ONLINE) && (ip == TRUE)) { TcpIp_ReportIp(TRUE); }
  if (ip == FALSE) { TcpIp_ReportIp(FALSE); }

  if (s_indPending == TRUE)
  {
    s_indPending = FALSE;
    EthSM_TcpIpModeIndication(s_cfg->EthIfCtrlIdx, s_state);
  }

  s_diag.state = s_state;
  s_diag.ipAddr = ip4_addr_get_u32(netif_ip4_addr(s_netif));
  s_diag.socketsUsed = 0U;
  for (i = 0U; i < TCPIP_MAX_SOCKETS; i++)
  {
    if (s_sock[i].kind != TCPIP_SOCK_FREE) { s_diag.socketsUsed++; }
  }
}

/* ------------------------------------------------------------------ */
/* Socket: tim / cap                                                    */
/* ------------------------------------------------------------------ */

static sint16 TcpIp_AllocSock(uint8 kind, void *pcb)
{
  TcpIp_SocketIdType id;
  for (id = 0U; id < TCPIP_MAX_SOCKETS; id++)
  {
    if (s_sock[id].kind == TCPIP_SOCK_FREE)
    {
      s_sock[id].kind = kind;
      s_sock[id].pcb = pcb;
      s_sock[id].closeReq = 0U;
      s_sock[id].abortReq = 0U;
      return (sint16)id;
    }
  }
  return -1;
}

static TcpIp_SockType *TcpIp_GetSock(TcpIp_SocketIdType id)
{
  if ((s_init != TRUE) || (id >= TCPIP_MAX_SOCKETS) || (s_sock[id].kind == TCPIP_SOCK_FREE))
  {
    return NULL_PTR;
  }
  return &s_sock[id];
}

static void TcpIp_FillAddr(TcpIp_SockAddrInetType *a, const ip_addr_t *ip, u16_t port)
{
  a->domain = TCPIP_AF_INET;
  a->port = port;
  a->addr[0] = (ip != NULL) ? ip4_addr_get_u32(ip_2_ip4(ip)) : 0U;
}

/* ------------------------------------------------------------------ */
/* Callback lwIP                                                        */
/* ------------------------------------------------------------------ */

static void TcpIp_UdpRecv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
  TcpIp_SocketIdType id = ARG_SOCK(arg);
  TcpIp_SockAddrInetType ra;
  (void)pcb;

  if (p == NULL) { return; }
  if (TcpIp_GetSock(id) != NULL_PTR)
  {
    TcpIp_FillAddr(&ra, addr, port);
    if (p->next == NULL)
    {
      SoAd_RxIndication(id, (const TcpIp_SockAddrType *)&ra, (const uint8 *)p->payload, p->len);
    }
    else
    {
      /* datagram nam tren nhieu pbuf: gom lai de SoAd thay 1 khoi lien tuc */
      u16_t n = pbuf_copy_partial(p, s_udpTmp, (u16_t)((p->tot_len < TCPIP_UDP_RX_TMP_LEN) ? p->tot_len : TCPIP_UDP_RX_TMP_LEN), 0U);
      SoAd_RxIndication(id, (const TcpIp_SockAddrType *)&ra, s_udpTmp, n);
    }
  }
  pbuf_free(p);
}

static err_t TcpIp_TcpRecv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
  TcpIp_SocketIdType id = ARG_SOCK(arg);
  TcpIp_SockType *s = TcpIp_GetSock(id);
  TcpIp_SockAddrInetType ra;
  struct pbuf *q;
  (void)err;

  if ((s == NULL_PTR) || (s->kind != TCPIP_SOCK_TCP_CONN) || (s->closeReq != 0U) || (s->abortReq != 0U))
  {
    if (p != NULL) { tcp_recved(pcb, p->tot_len); pbuf_free(p); }
    return ERR_OK;
  }
  if (p == NULL)
  {
    SoAd_TcpIpEvent(id, TCPIP_TCP_FIN_RECEIVED);      /* SoAd se goi TcpIp_Close */
    return ERR_OK;
  }
  TcpIp_FillAddr(&ra, &pcb->remote_ip, pcb->remote_port);
  for (q = p; q != NULL; q = q->next)
  {
    /* SoAd chep du lieu roi goi TcpIp_TcpReceived -> tcp_recved */
    SoAd_RxIndication(id, (const TcpIp_SockAddrType *)&ra, (const uint8 *)q->payload, q->len);
  }
  pbuf_free(p);
  return ERR_OK;
}

static err_t TcpIp_TcpSent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
  TcpIp_SocketIdType id = ARG_SOCK(arg);
  (void)pcb;
  if (TcpIp_GetSock(id) != NULL_PTR)
  {
    SoAd_TxConfirmation(id, len);
  }
  return ERR_OK;
}

static void TcpIp_TcpErr(void *arg, err_t err)
{
  TcpIp_SocketIdType id = ARG_SOCK(arg);
  (void)err;
  if ((arg != NULL) && (TcpIp_GetSock(id) != NULL_PTR))
  {
    memset(&s_sock[id], 0, sizeof(s_sock[id]));       /* lwIP da giai phong pcb */
    SoAd_TcpIpEvent(id, TCPIP_TCP_RESET);
  }
}

static err_t TcpIp_TcpAccept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
  TcpIp_SocketIdType lid = ARG_SOCK(arg);
  TcpIp_SockAddrInetType ra;
  sint16 nid;

  if ((err != ERR_OK) || (newpcb == NULL) || (TcpIp_GetSock(lid) == NULL_PTR))
  {
    return ERR_VAL;
  }
  nid = TcpIp_AllocSock(TCPIP_SOCK_TCP_CONN, newpcb);
  if (nid < 0)
  {
    tcp_abort(newpcb);
    return ERR_ABRT;
  }
  tcp_arg(newpcb, SOCK_ARG(nid));
  tcp_recv(newpcb, TcpIp_TcpRecv);
  tcp_sent(newpcb, TcpIp_TcpSent);
  tcp_err(newpcb, TcpIp_TcpErr);
  TcpIp_FillAddr(&ra, &newpcb->remote_ip, newpcb->remote_port);
  if (SoAd_TcpAccepted(lid, (TcpIp_SocketIdType)nid, (const TcpIp_SockAddrType *)&ra) != E_OK)
  {
    memset(&s_sock[nid], 0, sizeof(s_sock[nid]));
    tcp_arg(newpcb, NULL);
    tcp_abort(newpcb);
    return ERR_ABRT;
  }
  return ERR_OK;
}

/* ------------------------------------------------------------------ */
/* API socket                                                           */
/* ------------------------------------------------------------------ */

Std_ReturnType TcpIp_SoAdGetSocket(TcpIp_DomainType Domain, TcpIp_ProtocolType Protocol, TcpIp_SocketIdType *SocketIdPtr)
{
  sint16 id;

  if ((s_init != TRUE) || (Domain != TCPIP_AF_INET) || (SocketIdPtr == NULL_PTR))
  {
    return E_NOT_OK;
  }
  if (Protocol == TCPIP_IPPROTO_UDP)
  {
    struct udp_pcb *u = udp_new();
    if (u == NULL) { return E_NOT_OK; }
    id = TcpIp_AllocSock(TCPIP_SOCK_UDP, u);
    if (id < 0) { udp_remove(u); return E_NOT_OK; }
    udp_recv(u, TcpIp_UdpRecv, SOCK_ARG(id));
  }
  else if (Protocol == TCPIP_IPPROTO_TCP)
  {
    struct tcp_pcb *t = tcp_new();
    if (t == NULL) { return E_NOT_OK; }
    id = TcpIp_AllocSock(TCPIP_SOCK_TCP_NEW, t);
    if (id < 0) { (void)tcp_close(t); return E_NOT_OK; }
  }
  else
  {
    return E_NOT_OK;
  }
  *SocketIdPtr = (TcpIp_SocketIdType)id;
  return E_OK;
}

Std_ReturnType TcpIp_Bind(TcpIp_SocketIdType SocketId, TcpIp_LocalAddrIdType LocalAddrId, uint16 *PortPtr)
{
  TcpIp_SockType *s = TcpIp_GetSock(SocketId);
  err_t e;

  if ((s == NULL_PTR) || (PortPtr == NULL_PTR) ||
      ((LocalAddrId != TCPIP_LOCAL_ADDR_ID) && (LocalAddrId != TCPIP_LOCALADDRID_ANY)))
  {
    return E_NOT_OK;
  }
  /* Bind vao IP_ADDR_ANY: socket song qua viec doi IP (DHCP) */
  if (s->kind == TCPIP_SOCK_UDP)
  {
    e = udp_bind((struct udp_pcb *)s->pcb, IP_ADDR_ANY, *PortPtr);
    if (e == ERR_OK) { *PortPtr = ((struct udp_pcb *)s->pcb)->local_port; }
  }
  else if (s->kind == TCPIP_SOCK_TCP_NEW)
  {
    e = tcp_bind((struct tcp_pcb *)s->pcb, IP_ADDR_ANY, *PortPtr);
    if (e == ERR_OK) { *PortPtr = ((struct tcp_pcb *)s->pcb)->local_port; }
  }
  else
  {
    e = ERR_VAL;
  }
  return (e == ERR_OK) ? E_OK : E_NOT_OK;
}

Std_ReturnType TcpIp_TcpListen(TcpIp_SocketIdType SocketId, uint16 MaxChannels)
{
  TcpIp_SockType *s = TcpIp_GetSock(SocketId);
  struct tcp_pcb *l;

  if ((s == NULL_PTR) || (s->kind != TCPIP_SOCK_TCP_NEW))
  {
    return E_NOT_OK;
  }
  l = tcp_listen_with_backlog((struct tcp_pcb *)s->pcb, (u8_t)((MaxChannels > 255U) ? 255U : MaxChannels));
  if (l == NULL)
  {
    return E_NOT_OK;                                  /* pcb cu van con, socket van TCP_NEW */
  }
  s->pcb = l;                                         /* lwIP da giai phong pcb cu, thay bang pcb listen */
  s->kind = TCPIP_SOCK_TCP_LISTEN;
  tcp_arg(l, SOCK_ARG(SocketId));
  tcp_accept(l, TcpIp_TcpAccept);
  return E_OK;
}

Std_ReturnType TcpIp_Close(TcpIp_SocketIdType SocketId, boolean Abort)
{
  TcpIp_SockType *s = TcpIp_GetSock(SocketId);

  if (s == NULL_PTR)
  {
    return E_NOT_OK;
  }
  switch (s->kind)
  {
    case TCPIP_SOCK_UDP:
      udp_remove((struct udp_pcb *)s->pcb);
      memset(s, 0, sizeof(*s));
      break;
    case TCPIP_SOCK_TCP_NEW:
    case TCPIP_SOCK_TCP_LISTEN:
      tcp_arg((struct tcp_pcb *)s->pcb, NULL);
      (void)tcp_close((struct tcp_pcb *)s->pcb);       /* pcb chua ket noi: luon giai phong ngay */
      memset(s, 0, sizeof(*s));
      break;
    case TCPIP_SOCK_TCP_CONN:
      if (Abort == TRUE) { s->abortReq = 1U; } else { s->closeReq = 1U; }   /* xu ly trong MainFunction */
      break;
    default:
      return E_NOT_OK;
  }
  return E_OK;
}

Std_ReturnType TcpIp_UdpTransmit(TcpIp_SocketIdType SocketId, const uint8 *DataPtr,
                                 const TcpIp_SockAddrType *RemoteAddrPtr, uint16 TotalLength)
{
  TcpIp_SockType *s = TcpIp_GetSock(SocketId);
  const TcpIp_SockAddrInetType *ra = (const TcpIp_SockAddrInetType *)RemoteAddrPtr;
  struct pbuf *p;
  ip_addr_t dst;
  err_t e;

  if ((s == NULL_PTR) || (s->kind != TCPIP_SOCK_UDP) || (DataPtr == NULL_PTR) || (ra == NULL_PTR) ||
      (ra->domain != TCPIP_AF_INET) || (s_state != TCPIP_STATE_ONLINE))
  {
    return E_NOT_OK;
  }
  p = pbuf_alloc(PBUF_TRANSPORT, TotalLength, PBUF_RAM);
  if (p == NULL)
  {
    return E_NOT_OK;
  }
  memcpy(p->payload, DataPtr, TotalLength);
  ip_addr_set_ip4_u32(&dst, ra->addr[0]);
  e = udp_sendto((struct udp_pcb *)s->pcb, p, &dst, ra->port);
  pbuf_free(p);
  return (e == ERR_OK) ? E_OK : E_NOT_OK;
}

Std_ReturnType TcpIp_TcpTransmit(TcpIp_SocketIdType SocketId, const uint8 *DataPtr,
                                 uint32 AvailableLength, boolean ForceRetrieve)
{
  TcpIp_SockType *s = TcpIp_GetSock(SocketId);
  struct tcp_pcb *pcb;
  (void)ForceRetrieve;

  if ((s == NULL_PTR) || (s->kind != TCPIP_SOCK_TCP_CONN) || (s->closeReq != 0U) || (s->abortReq != 0U) ||
      (DataPtr == NULL_PTR) || (AvailableLength == 0U) || (AvailableLength > 0xFFFFU))
  {
    return E_NOT_OK;                                  /* LECH SWS: DataPtr = NULL (CopyTxData) khong ho tro */
  }
  pcb = (struct tcp_pcb *)s->pcb;
  if (tcp_sndbuf(pcb) < AvailableLength)
  {
    return E_NOT_OK;                                  /* bo dem gui day: thu lai sau */
  }
  if (tcp_write(pcb, DataPtr, (u16_t)AvailableLength, TCP_WRITE_FLAG_COPY) != ERR_OK)
  {
    return E_NOT_OK;
  }
  (void)tcp_output(pcb);
  return E_OK;
}

Std_ReturnType TcpIp_TcpReceived(TcpIp_SocketIdType SocketId, uint32 Length)
{
  TcpIp_SockType *s = TcpIp_GetSock(SocketId);
  if ((s == NULL_PTR) || (s->kind != TCPIP_SOCK_TCP_CONN) || (s->pcb == NULL))
  {
    return E_NOT_OK;
  }
  tcp_recved((struct tcp_pcb *)s->pcb, (u16_t)((Length > 0xFFFFU) ? 0xFFFFU : Length));
  return E_OK;
}

Std_ReturnType TcpIp_GetIpAddr(TcpIp_LocalAddrIdType LocalAddrId, TcpIp_SockAddrType *IpAddrPtr,
                               uint8 *NetmaskPtr, TcpIp_SockAddrType *DefaultRouterPtr)
{
  if ((s_init != TRUE) || (LocalAddrId != TCPIP_LOCAL_ADDR_ID))
  {
    return E_NOT_OK;
  }
  if (IpAddrPtr != NULL_PTR)
  {
    TcpIp_SockAddrInetType *a = (TcpIp_SockAddrInetType *)IpAddrPtr;
    a->domain = TCPIP_AF_INET; a->port = 0U; a->addr[0] = ip4_addr_get_u32(netif_ip4_addr(s_netif));
  }
  if (DefaultRouterPtr != NULL_PTR)
  {
    TcpIp_SockAddrInetType *a = (TcpIp_SockAddrInetType *)DefaultRouterPtr;
    a->domain = TCPIP_AF_INET; a->port = 0U; a->addr[0] = ip4_addr_get_u32(netif_ip4_gw(s_netif));
  }
  if (NetmaskPtr != NULL_PTR)
  {
    uint32 m = lwip_ntohl(ip4_addr_get_u32(netif_ip4_netmask(s_netif)));
    uint8 bits = 0U;
    while ((m & 0x80000000UL) != 0U) { bits++; m <<= 1; }
    *NetmaskPtr = bits;
  }
  return E_OK;
}

const TcpIp_Lsn_DiagType *TcpIp_Lsn_GetDiag(void)
{
  return &s_diag;
}
