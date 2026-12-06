/*
 * l14_someip.c - Bai 14: mot SOME/IP server nho va SOME/IP-SD tren lwIP raw UDP.
 * Ly thuyet: docs/lesson14-someip.html, muc 9 la bai tap.
 *
 * Service duoc cung cap (server):
 *   Service ID 0x1234, Instance ID 0x0001, Major 1, Minor 0
 *   Endpoint: <IP board>:30509 / UDP
 *   Method 0x0001 Add  : REQUEST, payload uint32 a, uint32 b (big-endian) -> RESPONSE uint32 a+b
 *   Method 0x0002 Echo : REQUEST, tra lai nguyen payload
 *   Method 0x0003 Reset: REQUEST_NO_RETURN (fire & forget), dat l14_event_counter = 0
 *   Event  0x8001 Counter trong Eventgroup 0x0001: payload uint32 counter, uint32 uptime_ms,
 *          gui moi l14_event_period_ms toi tung subscriber.
 *
 * Service Discovery (SD): UDP port 30490, multicast 224.224.224.245.
 *   Initial Wait (ngau nhien 10..100 ms) -> Repetition (3 lan, 200/400/800 ms) -> Main (Offer moi 2 s)
 *   Tra loi FindService, SubscribeEventgroup (Ack/Nack), StopSubscribe.
 *
 * Luu y: day la lwIP raw API, KHONG phai stack AUTOSAR tu viet o bai 8-12.
 * Trong AUTOSAR, SOME/IP nam tren SoAd, con phan SD la module Sd.
 *
 * Bien xem trong Live Expressions:
 *   l14_sd_state        : 0 = cho IP, 1 = Initial Wait, 2 = Repetition, 3 = Main, 4 = da StopOffer
 *   l14_igmp_joined     : 1 = da join nhom 224.224.224.245 (IGMP report da gui)
 *   l14_macffr          : thanh ghi MACFFR sau khi bat PassAllMulticast (bit 4 = PAM)
 *   l14_offer_tx        : so OfferService da gui (multicast + unicast)
 *   l14_stopoffer_tx    : so StopOfferService (TTL = 0) da gui
 *   l14_sd_rx, l14_sd_bad : so goi SD nhan duoc / bi bo vi sai dinh dang
 *   l14_find_rx         : so entry FindService nhan duoc
 *   l14_sub_rx, l14_ack_tx, l14_nack_tx : Subscribe nhan duoc, Ack / Nack da gui
 *   l14_sub_count       : so subscriber dang hoat dong
 *   l14_sub0_ip, l14_sub0_port : endpoint cua subscriber dau tien (ip xem dang Hex, byte cao = so dau)
 *   l14_req_rx          : so goi gui toi port 30509
 *   l14_rx_bad          : so goi bi bo vi L14_ParseHeader() bao loi (bai 14.4: luc dau tang lien tuc)
 *   l14_resp_tx, l14_err_tx : RESPONSE / ERROR da gui
 *   l14_ff_rx           : so REQUEST_NO_RETURN da xu ly
 *   l14_last_method, l14_last_client, l14_last_session, l14_last_rc : thong tin request gan nhat
 *   l14_last_a, l14_last_b, l14_last_sum : tham so va ket qua cua lan goi Add gan nhat
 *   l14_event_counter, l14_event_tx, l14_event_period_ms
 *   l14_sd_session      : Session ID cua goi SD multicast gan nhat
 *
 * l14_cmd (ghi so, tu ve 0 khi xong):
 *   1 = StopOfferService (gui Offer voi TTL = 0, xoa moi subscriber, dung SD)
 *   2 = Offer lai tu dau (Initial Wait -> Repetition -> Main)
 *   3 = gui event Counter ngay lap tuc
 *   4 = xoa cac bo dem thong ke
 *   5 = xoa moi subscriber (khong bao cho client)
 *   6 = dao bit PassAllMulticast cua bo loc MAC (thi nghiem bai 14.6)
 */
#include "l14_someip.h"
#include "main.h"
#include "lwip/udp.h"
#include "lwip/igmp.h"
#include "lwip/pbuf.h"
#include "lwip/ip_addr.h"
#include "lwip/netif.h"
#include <string.h>

/* ===================== Cau hinh ===================== */
#define L14_SERVICE_ID        0x1234U
#define L14_INSTANCE_ID       0x0001U
#define L14_MAJOR_VERSION     0x01U
#define L14_MINOR_VERSION     0x00000000UL
#define L14_INTERFACE_VERSION 0x01U       /* = major version cua interface */
#define L14_METHOD_ADD        0x0001U
#define L14_METHOD_ECHO       0x0002U
#define L14_METHOD_RESET      0x0003U
#define L14_EVENT_COUNTER     0x8001U     /* bit 15 = 1: day la event */
#define L14_EVENTGROUP_ID     0x0001U

#define L14_SVC_PORT          30509U      /* endpoint cua service (UDP) */
#define L14_SD_PORT           30490U      /* port SOME/IP-SD */
#define L14_SD_MC_A 224
#define L14_SD_MC_B 224
#define L14_SD_MC_C 224
#define L14_SD_MC_D 245

#define L14_OFFER_TTL_S        5U         /* TTL trong OfferService (giay) */
#define L14_INITIAL_DELAY_MIN  10U        /* ms */
#define L14_INITIAL_DELAY_MAX  100U
#define L14_REP_BASE_DELAY     200U
#define L14_REP_MAX            3U
#define L14_CYCLIC_OFFER_DELAY 2000U
#define L14_MAX_SUBSCRIBERS    4U

/* ===================== Hang so SOME/IP ===================== */
#define SOMEIP_HDR_LEN         16U
#define SOMEIP_PROTO_VERSION   0x01U
#define MT_REQUEST             0x00U
#define MT_REQUEST_NO_RETURN   0x01U
#define MT_NOTIFICATION        0x02U
#define MT_RESPONSE            0x80U
#define MT_ERROR               0x81U
#define E_OK                   0x00U
#define E_NOT_OK               0x01U
#define E_UNKNOWN_SERVICE      0x02U
#define E_UNKNOWN_METHOD       0x03U
#define E_WRONG_PROTOCOL_VERSION  0x07U
#define E_WRONG_INTERFACE_VERSION 0x08U
#define E_MALFORMED_MESSAGE    0x09U
#define E_WRONG_MESSAGE_TYPE   0x0AU

#define SD_SERVICE_ID          0xFFFFU
#define SD_METHOD_ID           0x8100U
#define SD_FLAG_REBOOT         0x80U
#define SD_FLAG_UNICAST        0x40U
#define SD_ENTRY_FIND          0x00U
#define SD_ENTRY_OFFER         0x01U
#define SD_ENTRY_SUBSCRIBE     0x06U
#define SD_ENTRY_SUBSCRIBE_ACK 0x07U
#define SD_OPT_IPV4_ENDPOINT   0x04U
#define SD_L4_UDP              0x11U
#define SD_TTL_INFINITE        0xFFFFFFUL

#define L14_BUF_MAX            320U

enum { SD_WAIT_IP = 0, SD_INITIAL_WAIT = 1, SD_REPETITION = 2, SD_MAIN = 3, SD_STOPPED = 4 };

typedef struct
{
  uint16_t service;
  uint16_t method;
  uint32_t length;    /* so byte tu Request ID toi het payload = 8 + do dai payload */
  uint16_t client;
  uint16_t session;
  uint8_t  proto;
  uint8_t  iface;
  uint8_t  type;
  uint8_t  rc;
} L14_Header_t;

typedef struct
{
  uint8_t   used;
  ip_addr_t ip;
  uint16_t  port;
  uint32_t  expire;   /* HAL_GetTick() luc het han; khong dung neu infinite = 1 */
  uint8_t   infinite;
} L14_Subscriber_t;

extern struct netif gnetif;
extern ETH_HandleTypeDef heth;

/* ===================== Bien quan sat ===================== */
volatile uint32_t l14_sd_state = SD_WAIT_IP;
volatile uint32_t l14_igmp_joined = 0;
volatile uint32_t l14_macffr = 0;
volatile uint32_t l14_offer_tx = 0, l14_stopoffer_tx = 0;
volatile uint32_t l14_sd_rx = 0, l14_sd_bad = 0, l14_find_rx = 0;
volatile uint32_t l14_sub_rx = 0, l14_ack_tx = 0, l14_nack_tx = 0;
volatile uint32_t l14_sub_count = 0, l14_sub0_ip = 0, l14_sub0_port = 0;
volatile uint32_t l14_req_rx = 0, l14_rx_bad = 0, l14_resp_tx = 0, l14_err_tx = 0, l14_ff_rx = 0;
volatile uint32_t l14_last_method = 0, l14_last_client = 0, l14_last_session = 0, l14_last_rc = 0;
volatile uint32_t l14_last_a = 0, l14_last_b = 0, l14_last_sum = 0;
volatile uint32_t l14_event_counter = 0, l14_event_tx = 0;
volatile uint32_t l14_event_period_ms = 1000;
volatile uint32_t l14_sd_session = 0;
volatile uint32_t l14_cmd = 0;

static struct udp_pcb *s_sdPcb = NULL;
static struct udp_pcb *s_svcPcb = NULL;
static ip_addr_t s_sdGroup;
static L14_Subscriber_t s_subs[L14_MAX_SUBSCRIBERS];
static uint8_t  s_rx[L14_BUF_MAX];
static uint8_t  s_tx[L14_BUF_MAX];
static uint32_t s_due = 0, s_lastEvent = 0, s_rand = 0x1234ABCDUL;
static uint8_t  s_rep = 0;
/* SD: Session ID dem rieng cho multicast va unicast; Reboot flag = 1 cho toi khi Session ID quay vong */
static uint16_t s_sessMc = 0, s_sessUc = 0;
static uint8_t  s_rebootMc = 1, s_rebootUc = 1;
static uint16_t s_evtSession = 0;
static uint8_t  s_rebootEvt = 1;   /* event khong co Reboot flag, chi dung cho NextSession() */

/* ===================== Doc/ghi big-endian ===================== */
static uint16_t Get16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static uint32_t Get24(const uint8_t *p) { return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]; }
static uint32_t Get32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void Put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void Put24(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 16); p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)v; }
static void Put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* Session ID: 1..0xFFFF, khong bao gio = 0 (0 nghia la khong dung session handling) */
static uint16_t NextSession(uint16_t *s, uint8_t *reboot)
{
  if (*s == 0xFFFFU) { *s = 1U; *reboot = 0U; }
  else { (*s)++; }
  return *s;
}

/* ===================== BAI 14.4: viet ham nay ===================== */

/*
 * Doc 16 byte header SOME/IP (big-endian) tu buf vao *h.
 *   byte 0..1  Service ID      byte 2..3  Method/Event ID
 *   byte 4..7  Length          byte 8..9  Client ID      byte 10..11 Session ID
 *   byte 12    Protocol Ver.   byte 13    Interface Ver. byte 14 Message Type  byte 15 Return Code
 * Tra ve 1 neu hop le: len >= 16 VA truong Length == len - 8. Nguoc lai tra ve 0.
 * Dung Get16() / Get32() o tren.
 */
static uint8_t L14_ParseHeader(const uint8_t *buf, uint16_t len, L14_Header_t *h)
{
  /* TODO: kiem tra len, dien cac truong cua *h, kiem tra Length */
  (void)buf;
  (void)len;
  memset(h, 0, sizeof(*h));
  return 0U;   /* chua lam: moi request bi bo, l14_rx_bad tang. Server khong tra loi gi. */
}

/* ================================================================== */

static void WriteHeader(uint8_t *p, uint16_t service, uint16_t method, uint32_t payloadLen,
                        uint16_t client, uint16_t session, uint8_t iface, uint8_t type, uint8_t rc)
{
  Put16(&p[0], service);
  Put16(&p[2], method);
  Put32(&p[4], 8U + payloadLen);
  Put16(&p[8], client);
  Put16(&p[10], session);
  p[12] = SOMEIP_PROTO_VERSION;
  p[13] = iface;
  p[14] = type;
  p[15] = rc;
}

static void SendRaw(struct udp_pcb *pcb, const ip_addr_t *dst, uint16_t port, const uint8_t *data, uint16_t len)
{
  struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, len, PBUF_RAM);
  if (p == NULL) return;
  memcpy(p->payload, data, len);
  (void)udp_sendto(pcb, p, dst, port);
  pbuf_free(p);
}

static uint32_t Rand(void)
{
  s_rand = s_rand * 1103515245UL + 12345UL + HAL_GetTick();
  return s_rand >> 8;
}

/* ===================== Subscriber ===================== */
static void UpdateSubView(void)
{
  uint32_t n = 0;
  l14_sub0_ip = 0; l14_sub0_port = 0;
  for (uint32_t i = 0; i < L14_MAX_SUBSCRIBERS; i++)
  {
    if (!s_subs[i].used) continue;
    if (n == 0U)
    {
      l14_sub0_ip = lwip_ntohl(ip_2_ip4(&s_subs[i].ip)->addr);
      l14_sub0_port = s_subs[i].port;
    }
    n++;
  }
  l14_sub_count = n;
}

static void DropAllSubscribers(void)
{
  memset(s_subs, 0, sizeof(s_subs));
  UpdateSubView();
}

static uint8_t AddSubscriber(const ip_addr_t *ip, uint16_t port, uint32_t ttl)
{
  int32_t freeIdx = -1;
  for (uint32_t i = 0; i < L14_MAX_SUBSCRIBERS; i++)
  {
    if (s_subs[i].used && ip_addr_cmp(&s_subs[i].ip, ip) && s_subs[i].port == port)
    {
      freeIdx = (int32_t)i;   /* da co: chi gia han TTL */
      break;
    }
    if (!s_subs[i].used && freeIdx < 0) freeIdx = (int32_t)i;
  }
  if (freeIdx < 0) return 0U;
  L14_Subscriber_t *s = &s_subs[freeIdx];
  s->used = 1U;
  ip_addr_copy(s->ip, *ip);
  s->port = port;
  s->infinite = (ttl == SD_TTL_INFINITE) ? 1U : 0U;
  /* gioi han ~23 ngay de ttl * 1000 khong tran 32 bit va phep so sanh co dau van dung */
  s->expire = HAL_GetTick() + ((ttl > 2000000UL) ? 2000000UL : ttl) * 1000U;
  UpdateSubView();
  return 1U;
}

static void RemoveSubscriber(const ip_addr_t *ip, uint16_t port)
{
  for (uint32_t i = 0; i < L14_MAX_SUBSCRIBERS; i++)
  {
    if (s_subs[i].used && ip_addr_cmp(&s_subs[i].ip, ip) && s_subs[i].port == port) s_subs[i].used = 0U;
  }
  UpdateSubView();
}

static void ExpireSubscribers(void)
{
  uint32_t now = HAL_GetTick();
  uint8_t changed = 0;
  for (uint32_t i = 0; i < L14_MAX_SUBSCRIBERS; i++)
  {
    if (s_subs[i].used && !s_subs[i].infinite && (int32_t)(now - s_subs[i].expire) >= 0)
    {
      s_subs[i].used = 0U;   /* client khong gia han Subscribe kip truoc khi het TTL */
      changed = 1U;
    }
  }
  if (changed) UpdateSubView();
}

/* ===================== Gui SD ===================== */

/*
 * Mot goi SD gom: header SOME/IP (16) | Flags(1) Reserved(3) | Len entries(4) | entries | Len options(4) | options
 * Bai nay moi goi chi co 1 entry (16 byte) va 0 hoac 1 option.
 */
static void SdSend(const ip_addr_t *dst, uint16_t port, uint8_t multicast,
                   const uint8_t *entry, const uint8_t *opt, uint16_t optLen)
{
  uint8_t *p = s_tx;
  uint16_t sdLen = (uint16_t)(4U + 4U + 16U + 4U + optLen);
  uint16_t session;
  uint8_t  flags;

  if (multicast) { session = NextSession(&s_sessMc, &s_rebootMc); flags = s_rebootMc ? SD_FLAG_REBOOT : 0U; l14_sd_session = session; }
  else           { session = NextSession(&s_sessUc, &s_rebootUc); flags = s_rebootUc ? SD_FLAG_REBOOT : 0U; }
  flags |= SD_FLAG_UNICAST;   /* luon = 1: "toi nhan duoc goi SD unicast" */

  WriteHeader(p, SD_SERVICE_ID, SD_METHOD_ID, sdLen, 0x0000U, session, 0x01U, MT_NOTIFICATION, E_OK);
  p += SOMEIP_HDR_LEN;
  p[0] = flags; p[1] = 0; p[2] = 0; p[3] = 0;
  Put32(&p[4], 16U);
  memcpy(&p[8], entry, 16U);
  Put32(&p[24], optLen);
  if (optLen) memcpy(&p[28], opt, optLen);
  SendRaw(s_sdPcb, dst, port, s_tx, (uint16_t)(SOMEIP_HDR_LEN + sdLen));
}

/* ttl = 0 -> StopOfferService */
static void SdSendOffer(const ip_addr_t *dst, uint16_t port, uint8_t multicast, uint32_t ttl)
{
  uint8_t e[16], o[12];
  const ip4_addr_t *me = netif_ip4_addr(&gnetif);
  uint32_t ip = lwip_ntohl(me->addr);

  e[0] = SD_ENTRY_OFFER;
  e[1] = 0;            /* Index 1st options: option so 0 */
  e[2] = 0;            /* Index 2nd options */
  e[3] = 0x10;         /* # of opt 1 = 1 (4 bit cao), # of opt 2 = 0 */
  Put16(&e[4], L14_SERVICE_ID);
  Put16(&e[6], L14_INSTANCE_ID);
  e[8] = L14_MAJOR_VERSION;
  Put24(&e[9], ttl);
  Put32(&e[12], L14_MINOR_VERSION);

  /* IPv4 Endpoint Option: Length = 9 (tinh tu sau truong Type), Type = 0x04 */
  Put16(&o[0], 0x0009U);
  o[2] = SD_OPT_IPV4_ENDPOINT;
  o[3] = 0;            /* Reserved */
  Put32(&o[4], ip);
  o[8] = 0;            /* Reserved */
  o[9] = SD_L4_UDP;
  Put16(&o[10], L14_SVC_PORT);

  SdSend(dst, port, multicast, e, o, sizeof(o));
  if (ttl) l14_offer_tx++; else l14_stopoffer_tx++;
}

static void SdSendAck(const ip_addr_t *dst, uint16_t port, uint16_t eventgroup, uint8_t counter, uint32_t ttl)
{
  uint8_t e[16];
  e[0] = SD_ENTRY_SUBSCRIBE_ACK;
  e[1] = 0; e[2] = 0; e[3] = 0;     /* khong co option (event gui unicast) */
  Put16(&e[4], L14_SERVICE_ID);
  Put16(&e[6], L14_INSTANCE_ID);
  e[8] = L14_MAJOR_VERSION;
  Put24(&e[9], ttl);                /* ttl = 0 -> Nack */
  e[12] = 0;
  e[13] = (uint8_t)(counter & 0x0FU);
  Put16(&e[14], eventgroup);
  SdSend(dst, port, 0U, e, NULL, 0U);
  if (ttl) l14_ack_tx++; else l14_nack_tx++;
}

static void SdSendMulticastOffer(uint32_t ttl)
{
  SdSendOffer(&s_sdGroup, L14_SD_PORT, 1U, ttl);
}

static uint8_t Offering(void)
{
  return (l14_sd_state == SD_REPETITION || l14_sd_state == SD_MAIN) ? 1U : 0U;
}

/* Tim IPv4 Endpoint Option (UDP) trong cac option index [first, first+count) */
static uint8_t FindUdpEndpoint(const uint8_t *opts, uint32_t optLen, uint8_t first, uint8_t count,
                               ip_addr_t *ip, uint16_t *port)
{
  uint32_t off = 0, idx = 0;
  while (off + 3U <= optLen)
  {
    uint16_t l = Get16(&opts[off]);
    uint8_t  t = opts[off + 2U];
    uint32_t size = 3U + l;
    if (off + size > optLen) return 0U;
    if (idx >= first && idx < (uint32_t)first + count && t == SD_OPT_IPV4_ENDPOINT && l == 9U && opts[off + 9U] == SD_L4_UDP)
    {
      ip_addr_set_ip4_u32(ip, lwip_htonl(Get32(&opts[off + 4U])));
      *port = Get16(&opts[off + 10U]);
      return 1U;
    }
    off += size;
    idx++;
  }
  return 0U;
}

/* ===================== Nhan SD (port 30490) ===================== */
static void SdHandleEntry(const uint8_t *e, uint8_t sdFlags, const uint8_t *opts, uint32_t optLen,
                          const ip_addr_t *src, uint16_t srcPort)
{
  uint8_t  type = e[0];
  uint16_t svc = Get16(&e[4]), inst = Get16(&e[6]);
  uint8_t  major = e[8];
  uint32_t ttl = Get24(&e[9]);
  uint8_t  match = (svc == L14_SERVICE_ID && (inst == 0xFFFFU || inst == L14_INSTANCE_ID) &&
                    (major == 0xFFU || major == L14_MAJOR_VERSION)) ? 1U : 0U;

  if (type == SD_ENTRY_FIND)
  {
    l14_find_rx++;
    if (match && Offering())
    {
      /* Client bao Unicast flag = 1 -> tra loi unicast, nguoc lai tra loi bang multicast */
      if (sdFlags & SD_FLAG_UNICAST) SdSendOffer(src, srcPort, 0U, L14_OFFER_TTL_S);
      else                           SdSendMulticastOffer(L14_OFFER_TTL_S);
    }
  }
  else if (type == SD_ENTRY_SUBSCRIBE)
  {
    uint8_t  i1 = e[1], i2 = e[2], n1 = (uint8_t)(e[3] >> 4), n2 = (uint8_t)(e[3] & 0x0FU);
    uint8_t  counter = (uint8_t)(e[13] & 0x0FU);
    uint16_t eg = Get16(&e[14]);
    ip_addr_t ip = IPADDR4_INIT(0);
    uint16_t port = 0;
    uint8_t  hasEp = FindUdpEndpoint(opts, optLen, i1, n1, &ip, &port);
    if (!hasEp) hasEp = FindUdpEndpoint(opts, optLen, i2, n2, &ip, &port);

    l14_sub_rx++;
    if (ttl == 0U)
    {
      /* StopSubscribeEventgroup: khong can tra loi */
      if (hasEp) RemoveSubscriber(&ip, port);
      return;
    }
    if (!match || inst == 0xFFFFU || eg != L14_EVENTGROUP_ID || !Offering() || !hasEp ||
        !AddSubscriber(&ip, port, ttl))
    {
      SdSendAck(src, srcPort, eg, counter, 0U);    /* Nack */
      return;
    }
    SdSendAck(src, srcPort, eg, counter, ttl);
  }
  else
  {
    /* Offer / Ack tu node khac: server nay bo qua */
  }
}

static void SdRecv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
  (void)arg; (void)pcb;
  uint16_t len = p->tot_len;
  if (len > L14_BUF_MAX) { l14_sd_bad++; pbuf_free(p); return; }
  pbuf_copy_partial(p, s_rx, len, 0);
  pbuf_free(p);
  l14_sd_rx++;

  /* Header SOME/IP + Flags(4) + LenEntries(4) + LenOptions(4) toi thieu */
  if (len < SOMEIP_HDR_LEN + 12U || Get16(&s_rx[0]) != SD_SERVICE_ID || Get16(&s_rx[2]) != SD_METHOD_ID ||
      Get32(&s_rx[4]) != (uint32_t)len - 8U || s_rx[12] != SOMEIP_PROTO_VERSION || s_rx[14] != MT_NOTIFICATION)
  {
    l14_sd_bad++;
    return;
  }
  const uint8_t *sd = &s_rx[SOMEIP_HDR_LEN];
  uint32_t sdLen = len - SOMEIP_HDR_LEN;
  uint8_t  flags = sd[0];
  uint32_t entLen = Get32(&sd[4]);
  if ((entLen % 16U) != 0U || 8U + entLen + 4U > sdLen) { l14_sd_bad++; return; }
  uint32_t optLen = Get32(&sd[8U + entLen]);
  if (12U + entLen + optLen > sdLen) { l14_sd_bad++; return; }
  const uint8_t *opts = &sd[12U + entLen];

  for (uint32_t off = 0; off < entLen; off += 16U)
  {
    SdHandleEntry(&sd[8U + off], flags, opts, optLen, addr, port);
  }
}

/* ===================== Service (port 30509) ===================== */
static void SendReply(const ip_addr_t *dst, uint16_t port, const L14_Header_t *req,
                      uint8_t type, uint8_t rc, const uint8_t *payload, uint16_t plen)
{
  if (plen > L14_BUF_MAX - SOMEIP_HDR_LEN) return;
  /* RESPONSE/ERROR chep lai Message ID va Request ID (Client ID + Session ID) cua request */
  WriteHeader(s_tx, req->service, req->method, plen, req->client, req->session, req->iface, type, rc);
  if (plen) memcpy(&s_tx[SOMEIP_HDR_LEN], payload, plen);
  SendRaw(s_svcPcb, dst, port, s_tx, (uint16_t)(SOMEIP_HDR_LEN + plen));
  l14_last_rc = rc;
  if (type == MT_ERROR) l14_err_tx++; else l14_resp_tx++;
}

static void SvcRecv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
  (void)arg; (void)pcb;
  L14_Header_t h;
  uint16_t len = p->tot_len;
  l14_req_rx++;
  if (len > L14_BUF_MAX) { l14_rx_bad++; pbuf_free(p); return; }
  pbuf_copy_partial(p, s_rx, len, 0);
  pbuf_free(p);

  if (!L14_ParseHeader(s_rx, len, &h)) { l14_rx_bad++; return; }   /* header khong tin duoc: bo, khong tra loi */

  const uint8_t *pl = &s_rx[SOMEIP_HDR_LEN];
  uint16_t plen = (uint16_t)(len - SOMEIP_HDR_LEN);
  uint8_t  needReply = (h.type == MT_REQUEST) ? 1U : 0U;   /* REQUEST_NO_RETURN: khong bao gio tra loi, ke ca loi */

  l14_last_method = h.method; l14_last_client = h.client; l14_last_session = h.session;

  if (h.type != MT_REQUEST && h.type != MT_REQUEST_NO_RETURN) { l14_rx_bad++; return; }
  if (h.proto != SOMEIP_PROTO_VERSION) { if (needReply) SendReply(addr, port, &h, MT_ERROR, E_WRONG_PROTOCOL_VERSION, NULL, 0); return; }
  if (h.service != L14_SERVICE_ID)     { if (needReply) SendReply(addr, port, &h, MT_ERROR, E_UNKNOWN_SERVICE, NULL, 0); return; }
  if (h.iface != L14_INTERFACE_VERSION){ if (needReply) SendReply(addr, port, &h, MT_ERROR, E_WRONG_INTERFACE_VERSION, NULL, 0); return; }

  switch (h.method)
  {
    case L14_METHOD_ADD:
      if (!needReply) return;            /* Add la method request/response; goi kieu fire&forget thi bo */
      if (plen != 8U) { SendReply(addr, port, &h, MT_ERROR, E_MALFORMED_MESSAGE, NULL, 0); return; }
      {
        uint8_t out[4];
        l14_last_a = Get32(&pl[0]);
        l14_last_b = Get32(&pl[4]);
        l14_last_sum = l14_last_a + l14_last_b;   /* tran so thi quay vong 32 bit */
        Put32(out, l14_last_sum);
        SendReply(addr, port, &h, MT_RESPONSE, E_OK, out, 4U);
      }
      break;

    case L14_METHOD_ECHO:
      if (needReply) SendReply(addr, port, &h, MT_RESPONSE, E_OK, pl, plen);
      break;

    case L14_METHOD_RESET:
      if (h.type != MT_REQUEST_NO_RETURN) { SendReply(addr, port, &h, MT_ERROR, E_WRONG_MESSAGE_TYPE, NULL, 0); return; }
      l14_event_counter = 0;
      l14_ff_rx++;
      break;

    default:
      if (needReply) SendReply(addr, port, &h, MT_ERROR, E_UNKNOWN_METHOD, NULL, 0);
      break;
  }
}

/* ===================== Event ===================== */
static void SendEvent(void)
{
  uint8_t pl[8];
  if (l14_sub_count == 0U) return;
  l14_event_counter++;
  Put32(&pl[0], l14_event_counter);
  Put32(&pl[4], HAL_GetTick());
  /* Event: Client ID = 0, Session ID tang moi lan gui, Message Type = NOTIFICATION */
  WriteHeader(s_tx, L14_SERVICE_ID, L14_EVENT_COUNTER, sizeof(pl), 0x0000U,
              NextSession(&s_evtSession, &s_rebootEvt), L14_INTERFACE_VERSION, MT_NOTIFICATION, E_OK);
  memcpy(&s_tx[SOMEIP_HDR_LEN], pl, sizeof(pl));
  for (uint32_t i = 0; i < L14_MAX_SUBSCRIBERS; i++)
  {
    if (!s_subs[i].used) continue;
    SendRaw(s_svcPcb, &s_subs[i].ip, s_subs[i].port, s_tx, (uint16_t)(SOMEIP_HDR_LEN + sizeof(pl)));
    l14_event_tx++;
  }
}

/* ===================== SD state machine ===================== */
static void StartOffer(void)
{
  uint32_t now = HAL_GetTick();
  s_due = now + L14_INITIAL_DELAY_MIN + (Rand() % (L14_INITIAL_DELAY_MAX - L14_INITIAL_DELAY_MIN + 1U));
  l14_sd_state = SD_INITIAL_WAIT;
}

static void SdMain(void)
{
  uint32_t now = HAL_GetTick();
  uint8_t  hasIp = (!ip4_addr_isany_val(*netif_ip4_addr(&gnetif)) && netif_is_link_up(&gnetif)) ? 1U : 0U;

  if (!hasIp)
  {
    if (l14_sd_state != SD_WAIT_IP && l14_sd_state != SD_STOPPED)
    {
      l14_sd_state = SD_WAIT_IP;   /* mat link/IP: quay lai cho, roi bat dau lai tu Initial Wait */
      DropAllSubscribers();
    }
    return;
  }

  switch (l14_sd_state)
  {
    case SD_WAIT_IP:
      if (!l14_igmp_joined)
      {
        /* Join nhom SD de nhan FindService gui multicast. lwIP gui IGMPv2 Membership Report. */
        if (igmp_joingroup_netif(&gnetif, ip_2_ip4(&s_sdGroup)) == ERR_OK) l14_igmp_joined = 1U;
      }
      StartOffer();
      break;

    case SD_INITIAL_WAIT:
      if ((int32_t)(now - s_due) >= 0)
      {
        SdSendMulticastOffer(L14_OFFER_TTL_S);
        s_rep = 0;
        s_due = now + L14_REP_BASE_DELAY;
        l14_sd_state = SD_REPETITION;
      }
      break;

    case SD_REPETITION:
      if ((int32_t)(now - s_due) >= 0)
      {
        SdSendMulticastOffer(L14_OFFER_TTL_S);
        s_rep++;
        if (s_rep >= L14_REP_MAX)
        {
          s_due = now + L14_CYCLIC_OFFER_DELAY;
          l14_sd_state = SD_MAIN;
        }
        else
        {
          s_due = now + ((uint32_t)L14_REP_BASE_DELAY << s_rep);   /* 200, 400, 800 ms */
        }
      }
      break;

    case SD_MAIN:
      if ((int32_t)(now - s_due) >= 0)
      {
        SdSendMulticastOffer(L14_OFFER_TTL_S);
        s_due += L14_CYCLIC_OFFER_DELAY;
        if ((int32_t)(now - s_due) >= 0) s_due = now + L14_CYCLIC_OFFER_DELAY;   /* bi tre qua lau: dat lai */
      }
      break;

    default:   /* SD_STOPPED: im lang cho toi khi l14_cmd = 2 */
      break;
  }
}

/* Bo loc MAC: mac dinh MAC bo frame multicast. PAM (bit 4 cua MACFFR) = 1: cho qua moi multicast. */
static void SetPassAllMulticast(uint8_t on)
{
  ETH_MACFilterConfigTypeDef filter;
  if (HAL_ETH_GetMACFilterConfig(&heth, &filter) == HAL_OK)
  {
    filter.PassAllMulticast = on ? ENABLE : DISABLE;
    (void)HAL_ETH_SetMACFilterConfig(&heth, &filter);
  }
  l14_macffr = heth.Instance->MACFFR;
}

static void HandleCmd(void)
{
  switch (l14_cmd)
  {
    case 1:
      if (Offering() && !ip4_addr_isany_val(*netif_ip4_addr(&gnetif))) SdSendMulticastOffer(0U);   /* StopOffer = Offer voi TTL 0 */
      DropAllSubscribers();
      l14_sd_state = SD_STOPPED;
      break;
    case 2:
      l14_sd_state = SD_WAIT_IP;   /* SdMain se chuyen sang Initial Wait khi co IP */
      break;
    case 3:
      SendEvent();
      s_lastEvent = HAL_GetTick();
      break;
    case 4:
      l14_offer_tx = l14_stopoffer_tx = l14_sd_rx = l14_sd_bad = l14_find_rx = 0;
      l14_sub_rx = l14_ack_tx = l14_nack_tx = 0;
      l14_req_rx = l14_rx_bad = l14_resp_tx = l14_err_tx = l14_ff_rx = 0;
      l14_event_tx = 0;
      break;
    case 5:
      DropAllSubscribers();
      break;
    case 6:
      SetPassAllMulticast((heth.Instance->MACFFR & ETH_MACFFR_PAM) ? 0U : 1U);
      break;
    default:
      break;
  }
  l14_cmd = 0;
}

void L14_Init(void)
{
  IP_ADDR4(&s_sdGroup, L14_SD_MC_A, L14_SD_MC_B, L14_SD_MC_C, L14_SD_MC_D);
  s_rand ^= ((uint32_t)gnetif.hwaddr[4] << 8) ^ gnetif.hwaddr[5] ^ HAL_GetTick();

  /* 1. Bat IGMP tren netif: ethernetif.c khong dat co nay nen netif_add() da khong goi igmp_start() */
  if ((gnetif.flags & NETIF_FLAG_IGMP) == 0U)
  {
    netif_set_flags(&gnetif, NETIF_FLAG_IGMP);
    (void)igmp_start(&gnetif);   /* them nhom 224.0.0.1 (all systems) */
  }

  /* 2. Bo loc MAC phai cho frame multicast 01:00:5E:60:E0:F5 di qua */
  SetPassAllMulticast(1U);

  /* 3. Hai socket UDP: SD 30490 va service 30509 */
  s_sdPcb = udp_new();
  if (s_sdPcb != NULL)
  {
    (void)udp_bind(s_sdPcb, IP_ADDR_ANY, L14_SD_PORT);
    udp_recv(s_sdPcb, SdRecv, NULL);
  }
  s_svcPcb = udp_new();
  if (s_svcPcb != NULL)
  {
    (void)udp_bind(s_svcPcb, IP_ADDR_ANY, L14_SVC_PORT);
    udp_recv(s_svcPcb, SvcRecv, NULL);
  }

  DropAllSubscribers();
  l14_sd_state = SD_WAIT_IP;
  s_lastEvent = HAL_GetTick();
}

void L14_MainFunction(void)
{
  if (s_sdPcb == NULL || s_svcPcb == NULL) return;   /* het udp_pcb (MEMP_NUM_UDP_PCB) */

  HandleCmd();
  SdMain();
  ExpireSubscribers();

  if (l14_event_period_ms != 0U && HAL_GetTick() - s_lastEvent >= l14_event_period_ms)
  {
    s_lastEvent = HAL_GetTick();
    SendEvent();
  }
}
