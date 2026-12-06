/*
 * l15_doip.c - Bai 15: DoIP (ISO 13400-2) - mot DoIP entity toi gian chay tren lwIP raw API.
 * Ly thuyet: docs/lesson15-doip.html, muc 10 la bai tap.
 * Cong cu PC: tools/lesson15_doip_tester.py
 *
 * Board dong vai mot DoIP node (khong phai gateway):
 *   Logical address cua ECU : 0x1001 (L15_ENTITY_LA), dia chi chuc nang (functional) 0xE400
 *   Tester duoc chap nhan   : source address 0x0E00..0x0FFF (vi du 0x0E80)
 *   VIN (gia)               : "WSTM32F4LAN872001"
 *   EID = GID               : MAC cua board 00:80:E1:00:00:00
 *   UDP 13400 : vehicle identification request (0x0001/0x0002/0x0003) -> tra loi unicast 0x0004
 *               power mode request 0x4003 -> 0x4004, entity status 0x4001 -> TODO cua nguoi hoc
 *               khi vua co IP: gui vehicle announcement 0x0004 broadcast 3 lan, cach nhau 500 ms
 *   TCP 13400 : 1 socket. routing activation 0x0005 -> 0x0006, diagnostic message 0x8001 -> ACK 0x8002
 *               (hoac NACK 0x8003) roi phan hoi UDS trong 0x8001. Alive check 0x0007/0x0008.
 *   UDS       : 0x10 (01, 03), 0x3E, 0x22 (F190 VIN, F18C serial, 0100 bo dem, 0101 du lieu nguoi dung,
 *               F186 = TODO), 0x2E (0101, chi trong extended session). Dich vu khac -> 7F xx 11.
 *
 * Bien xem trong Live Expressions:
 *   l15_ip_bound, l15_ip[4]          : 1 = netif da co IP (bat dau announcement)
 *   l15_announce_sent                : so goi vehicle announcement da gui
 *   l15_udp_rx, l15_vir_rx           : so datagram UDP nhan / so vehicle identification request
 *   l15_tcp_state                    : 0 = chua co ket noi, 1 = socket da mo cho routing activation,
 *                                      2 = routing da kich hoat (registered)
 *   l15_tester_sa                    : dia chi tester da kich hoat routing
 *   l15_tcp_accepts, l15_tcp_rejected
 *   l15_close_reason                 : ly do socket dong gan nhat: 1 = tester gui FIN, 2 = loi TCP (RST...),
 *                                      3 = T_TCP_Initial_Inactivity, 4 = T_TCP_General_Inactivity,
 *                                      5 = het T_TCP_Alive_Check, 6 = header sai (generic NACK 0x00/0x04),
 *                                      7 = routing activation bi tu choi, 8 = diag message sai SA (NACK 0x02),
 *                                      9 = lenh l15_cmd, 10 = mat IP
 *   l15_ra_ok, l15_ra_denied, l15_ra_last_code
 *   l15_diag_rx, l15_diag_ack, l15_diag_nack, l15_diag_last_nack
 *   l15_uds_pos, l15_uds_neg, l15_last_sid, l15_last_nrc, l15_session (1 = default, 3 = extended)
 *   l15_generic_nack_tx, l15_last_generic_nack
 *   l15_alive_tx, l15_alive_rx
 *   l15_last_req[16], l15_last_req_len, l15_last_resp[16], l15_last_resp_len : byte UDS gan nhat
 *   l15_user_data                    : DID 0x0101 (ghi bang 2E 01 01 xx xx xx xx)
 *   l15_general_inactivity_ms        : co the sua khi debug (mac dinh 300000 = 5 phut)
 *
 * l15_cmd (ghi so, tu ve 0 khi xong):
 *   1 = gui lai vehicle announcement (3 lan)
 *   2 = gui alive check request (0x0007) tren socket TCP; khong co 0x0008 trong 500 ms -> dong socket
 *   3 = dong ket noi TCP binh thuong (FIN)
 *   4 = huy ket noi TCP (RST, tcp_abort)
 *   5 = xoa cac bo dem thong ke
 *   6 = ve default session ngay
 */
#include "l15_doip.h"
#include "main.h"
#include "lwip/netif.h"
#include "lwip/udp.h"
#include "lwip/tcp.h"
#include "lwip/pbuf.h"
#include "lwip/ip_addr.h"
#include <string.h>

extern struct netif gnetif;

/* ---------------- Hang so DoIP (ISO 13400-2) ---------------- */
#define DOIP_PORT               13400U   /* UDP_DISCOVERY va TCP_DATA */
#define DOIP_HDR_LEN            8U
#define DOIP_VER_2012           0x02U
#define DOIP_VER_2019           0x03U
#define DOIP_VER_DEFAULT        0xFFU    /* chi dung cho vehicle identification request */

#define PT_GENERIC_NACK         0x0000U
#define PT_VEH_ID_REQ           0x0001U
#define PT_VEH_ID_REQ_EID       0x0002U
#define PT_VEH_ID_REQ_VIN       0x0003U
#define PT_VEH_ANNOUNCE         0x0004U  /* vehicle announcement / identification response */
#define PT_ROUTING_ACT_REQ      0x0005U
#define PT_ROUTING_ACT_RES      0x0006U
#define PT_ALIVE_REQ            0x0007U
#define PT_ALIVE_RES            0x0008U
#define PT_ENTITY_STATUS_REQ    0x4001U
#define PT_ENTITY_STATUS_RES    0x4002U
#define PT_POWER_MODE_REQ       0x4003U
#define PT_POWER_MODE_RES       0x4004U
#define PT_DIAG_MSG             0x8001U
#define PT_DIAG_ACK             0x8002U
#define PT_DIAG_NACK            0x8003U

/* Ma generic NACK */
#define GNACK_INCORRECT_PATTERN 0x00U    /* sai version / inverse version -> dong socket */
#define GNACK_UNKNOWN_TYPE      0x01U
#define GNACK_TOO_LARGE         0x02U
#define GNACK_OUT_OF_MEMORY     0x03U
#define GNACK_INVALID_LEN       0x04U    /* -> dong socket */
#define GNACK_NONE              0xFFU    /* noi bo: header hop le */

/* Ma routing activation response */
#define RA_DENIED_UNKNOWN_SA    0x00U
#define RA_DENIED_SA_DIFFERENT  0x02U
#define RA_DENIED_UNSUP_TYPE    0x06U
#define RA_SUCCESS              0x10U

/* Ma diagnostic message NACK */
#define DNACK_INVALID_SA        0x02U
#define DNACK_UNKNOWN_TA        0x03U
#define DNACK_TOO_LARGE         0x04U

/* Thoi gian (ISO 13400-2, gia tri mac dinh) */
#define A_DOIP_ANNOUNCE_WAIT_MS     500U     /* cho ngau nhien 0..500 ms truoc announcement dau */
#define A_DOIP_ANNOUNCE_INTERVAL_MS 500U
#define A_DOIP_ANNOUNCE_NUM         3U
#define T_TCP_INITIAL_INACT_MS      2000U    /* mo socket ma khong routing activation */
#define T_TCP_GENERAL_INACT_MS      300000U  /* 5 phut khong co du lieu */
#define T_TCP_ALIVE_CHECK_MS        500U
#define UDS_S3_SERVER_MS            5000U    /* ISO 14229-2: khong co request -> ve default session */

/* ---------------- Cau hinh entity ---------------- */
#define L15_ENTITY_LA           0x1001U
#define L15_FUNC_LA             0xE400U
#define L15_TESTER_SA_MIN       0x0E00U
#define L15_TESTER_SA_MAX       0x0FFFU
#define L15_TCP_MAX_PAYLOAD     512U     /* lon hon -> generic NACK 0x02 */
#define L15_UDP_MAX_PAYLOAD     32U
#define L15_UDS_MAX             255U     /* UDS lon hon -> diag NACK 0x04 */
#define L15_UDS_RESP_MAX        64U

static const char L15_VIN[17]    = { 'W','S','T','M','3','2','F','4','L','A','N','8','7','2','0','0','1' };
static const char L15_SERIAL[]   = "SN-F407-000001";

enum { TCP_NONE = 0, TCP_SOCKET_INIT = 1, TCP_REGISTERED = 2 };
enum { CLOSE_NONE = 0, CLOSE_PEER_FIN, CLOSE_TCP_ERR, CLOSE_INITIAL_INACT, CLOSE_GENERAL_INACT,
       CLOSE_ALIVE_TIMEOUT, CLOSE_HEADER_ERR, CLOSE_RA_DENIED, CLOSE_DIAG_INVALID_SA, CLOSE_CMD, CLOSE_IP_LOST };

/* ---------------- Bien quan sat ---------------- */
volatile uint32_t l15_ip_bound = 0;
volatile uint8_t  l15_ip[4] = { 0 };
volatile uint32_t l15_announce_sent = 0;
volatile uint32_t l15_udp_rx = 0;
volatile uint32_t l15_vir_rx = 0;
volatile uint32_t l15_tcp_state = TCP_NONE;
volatile uint32_t l15_tester_sa = 0;
volatile uint32_t l15_tcp_accepts = 0;
volatile uint32_t l15_tcp_rejected = 0;
volatile uint32_t l15_close_reason = CLOSE_NONE;
volatile uint32_t l15_ra_ok = 0;
volatile uint32_t l15_ra_denied = 0;
volatile uint32_t l15_ra_last_code = 0;
volatile uint32_t l15_diag_rx = 0;
volatile uint32_t l15_diag_ack = 0;
volatile uint32_t l15_diag_nack = 0;
volatile uint32_t l15_diag_last_nack = 0;
volatile uint32_t l15_uds_pos = 0;
volatile uint32_t l15_uds_neg = 0;
volatile uint32_t l15_last_sid = 0;
volatile uint32_t l15_last_nrc = 0;
volatile uint32_t l15_session = 1;
volatile uint32_t l15_generic_nack_tx = 0;
volatile uint32_t l15_last_generic_nack = 0;
volatile uint32_t l15_alive_tx = 0;
volatile uint32_t l15_alive_rx = 0;
volatile uint32_t l15_tx_drop = 0;
volatile uint8_t  l15_last_req[16] = { 0 };
volatile uint32_t l15_last_req_len = 0;
volatile uint8_t  l15_last_resp[16] = { 0 };
volatile uint32_t l15_last_resp_len = 0;
volatile uint32_t l15_user_data = 0x12345678U;
volatile uint32_t l15_general_inactivity_ms = T_TCP_GENERAL_INACT_MS;
volatile uint32_t l15_cmd = 0;

/* ---------------- Trang thai noi bo ---------------- */
static struct udp_pcb *s_udp = NULL;
static struct tcp_pcb *s_listen = NULL;
static struct tcp_pcb *s_conn = NULL;

static uint32_t s_prevIp = 0;
static uint32_t s_annLeft = 0, s_annNext = 0;
static uint32_t s_rng = 1;

/* Bo ghep message tu dong byte TCP: header co the bi cat ngang giua 2 segment */
static uint8_t  s_hdr[DOIP_HDR_LEN];
static uint32_t s_hdrFill = 0;
static uint8_t  s_pay[L15_TCP_MAX_PAYLOAD];
static uint32_t s_payLen = 0, s_payFill = 0;
static uint32_t s_skip = 0;          /* so byte payload can bo qua (message qua lon) */
static uint8_t  s_inPayload = 0;
static uint8_t  s_connVer = DOIP_VER_2012;
static err_t    s_cbResult = ERR_OK; /* ERR_ABRT neu pcb bi abort trong luc xu ly recv */

static uint32_t s_tConn = 0, s_tLastRx = 0, s_tLastUds = 0;
static uint8_t  s_aliveWait = 0;
static uint32_t s_tAlive = 0;

/* ---------------- Tien ich ---------------- */
static uint16_t Get16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static uint32_t Get32(const uint8_t *p)
{
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static void Put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void Put32(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static uint32_t Rand(void)
{
  s_rng = s_rng * 1664525U + 1013904223U;
  return s_rng >> 8;
}

/* Ghi header DoIP 8 byte, tra ve 8 */
static uint32_t PutHdr(uint8_t *b, uint8_t ver, uint16_t type, uint32_t len)
{
  b[0] = ver;
  b[1] = (uint8_t)~ver;
  Put16(&b[2], type);
  Put32(&b[4], len);
  return DOIP_HDR_LEN;
}

static void CopyBytes(volatile uint8_t *dst, volatile uint32_t *dlen, const uint8_t *src, uint32_t n)
{
  uint32_t i;
  *dlen = n;
  for (i = 0; i < 16U; i++) dst[i] = (i < n) ? src[i] : 0U;
}

/* Payload type nay co duoc xu ly tren UDP (isUdp=1) / TCP (isUdp=0) khong */
static uint8_t TypeKnown(uint16_t type, uint8_t isUdp)
{
  if (type == PT_GENERIC_NACK) return 1U;
  if (isUdp)
  {
    return (type == PT_VEH_ID_REQ || type == PT_VEH_ID_REQ_EID || type == PT_VEH_ID_REQ_VIN ||
            type == PT_ENTITY_STATUS_REQ || type == PT_POWER_MODE_REQ) ? 1U : 0U;
  }
  return (type == PT_ROUTING_ACT_REQ || type == PT_ALIVE_RES || type == PT_DIAG_MSG) ? 1U : 0U;
}

static uint8_t LenValid(uint16_t type, uint32_t len)
{
  switch (type)
  {
    case PT_VEH_ID_REQ:        return (len == 0U) ? 1U : 0U;
    case PT_VEH_ID_REQ_EID:    return (len == 6U) ? 1U : 0U;
    case PT_VEH_ID_REQ_VIN:    return (len == 17U) ? 1U : 0U;
    case PT_ENTITY_STATUS_REQ: return (len == 0U) ? 1U : 0U;
    case PT_POWER_MODE_REQ:    return (len == 0U) ? 1U : 0U;
    case PT_ROUTING_ACT_REQ:   return (len == 7U || len == 11U) ? 1U : 0U;
    case PT_ALIVE_RES:         return (len == 2U) ? 1U : 0U;
    case PT_DIAG_MSG:          return (len >= 5U) ? 1U : 0U;   /* SA + TA + it nhat 1 byte UDS */
    case PT_GENERIC_NACK:      return (len == 1U) ? 1U : 0U;
    default:                   return 0U;
  }
}

/*
 * Kiem tra header theo thu tu cua ISO 13400-2:
 * pattern (version + inverse) -> payload type -> qua lon -> payload length.
 * Tra ve GNACK_NONE neu hop le, nguoc lai la ma generic NACK.
 */
static uint8_t HeaderCheck(const uint8_t *h, uint32_t maxPayload, uint8_t isUdp)
{
  uint8_t  ver  = h[0];
  uint16_t type = Get16(&h[2]);
  uint32_t len  = Get32(&h[4]);

  if ((uint8_t)~ver != h[1]) return GNACK_INCORRECT_PATTERN;
  if (ver == DOIP_VER_DEFAULT)
  {
    if (!(isUdp && (type == PT_VEH_ID_REQ || type == PT_VEH_ID_REQ_EID || type == PT_VEH_ID_REQ_VIN)))
      return GNACK_INCORRECT_PATTERN;
  }
  else if (ver != DOIP_VER_2012 && ver != DOIP_VER_2019)
  {
    return GNACK_INCORRECT_PATTERN;
  }
  if (!TypeKnown(type, isUdp)) return GNACK_UNKNOWN_TYPE;
  if (len > maxPayload)        return GNACK_TOO_LARGE;
  if (!LenValid(type, len))    return GNACK_INVALID_LEN;
  return GNACK_NONE;
}

static uint8_t ReplyVer(uint8_t reqVer)
{
  return (reqVer == DOIP_VER_2019) ? DOIP_VER_2019 : DOIP_VER_2012;
}

/* Payload 0x0004: VIN 17 + LA 2 + EID 6 + GID 6 + further action 1 = 32 byte (khong gui sync status) */
static uint32_t BuildVehicleId(uint8_t *b, uint8_t ver)
{
  uint32_t n = PutHdr(b, ver, PT_VEH_ANNOUNCE, 32U);
  memcpy(&b[n], L15_VIN, 17U);            n += 17U;
  Put16(&b[n], L15_ENTITY_LA);            n += 2U;
  memcpy(&b[n], gnetif.hwaddr, 6U);       n += 6U;   /* EID = MAC */
  memcpy(&b[n], gnetif.hwaddr, 6U);       n += 6U;   /* GID: khong co gateway nen dung lai MAC */
  b[n++] = 0x00U;                                    /* further action: khong can */
  return n;
}

/* ================================================================
 * TODO 15.4a (nguoi hoc): tra loi DoIP entity status request (0x4001).
 * Ghi payload 0x4002 vao out (KHONG gom header), tra ve so byte; tra 0 = chua lam.
 * Payload: node type (1) | max concurrent TCP sockets (1) | currently open sockets (1)
 *          | max data size (4, tuy chon).
 * Khi tra 0, entity gui generic NACK 0x01 (giong mot entity khong ho tro message nay) -> an toan.
 * ================================================================ */
static uint32_t EntityStatus_Student(uint8_t *out, uint32_t max)
{
  (void)out;
  (void)max;
  return 0U;
}

/* ================================================================
 * TODO 15.4b (nguoi hoc): them DID 0xF186 (ActiveDiagnosticSession) cho ReadDataByIdentifier.
 * Ghi du lieu DID vao out (khong gom 2 byte DID), tra ve so byte; tra 0 = DID khong ho tro.
 * Goi y: phien hien tai nam trong l15_session (0x01 default, 0x03 extended).
 * Khi tra 0 voi moi DID trong request, Uds tra NRC 0x31 -> an toan.
 * ================================================================ */
static uint32_t ReadDid_Student(uint16_t did, uint8_t *out, uint32_t max)
{
  (void)did;
  (void)out;
  (void)max;
  return 0U;
}

/* ---------------- UDS (ISO 14229-1), chi vai dich vu ---------------- */
static uint32_t ReadDid(uint16_t did, uint8_t *out, uint32_t max)
{
  uint32_t n;
  switch (did)
  {
    case 0xF190U: if (max < 17U) return 0U; memcpy(out, L15_VIN, 17U); return 17U;
    case 0xF18CU: n = sizeof(L15_SERIAL) - 1U; if (max < n) return 0U; memcpy(out, L15_SERIAL, n); return n;
    case 0x0100U: if (max < 4U) return 0U; Put32(out, l15_diag_rx); return 4U;   /* bo dem diag message */
    case 0x0101U: if (max < 4U) return 0U; Put32(out, l15_user_data); return 4U;
    default:      return ReadDid_Student(did, out, max);
  }
}

static uint32_t Nrc(uint8_t *r, uint8_t sid, uint8_t nrc)
{
  r[0] = 0x7FU; r[1] = sid; r[2] = nrc;
  return 3U;
}

/* Xu ly mot request UDS. Tra ve do dai response, 0 = khong tra loi (suppress). */
static uint32_t Uds(const uint8_t *q, uint32_t len, uint8_t *r, uint8_t functional)
{
  uint8_t sid = q[0];
  uint32_t n = 0;

  s_tLastUds = HAL_GetTick();

  switch (sid)
  {
    case 0x10U:   /* DiagnosticSessionControl */
    {
      uint8_t sub;
      if (len != 2U) { n = Nrc(r, sid, 0x13U); break; }
      sub = q[1] & 0x7FU;
      if (sub != 0x01U && sub != 0x03U) { n = Nrc(r, sid, 0x12U); break; }
      l15_session = sub;
      if (q[1] & 0x80U) return 0U;                 /* suppressPosRspMsgIndicationBit */
      r[0] = 0x50U; r[1] = sub;
      Put16(&r[2], 50U);                           /* P2server_max = 50 ms (don vi 1 ms) */
      Put16(&r[4], 500U);                          /* P2*server_max = 5000 ms (don vi 10 ms) */
      n = 6U;
      break;
    }
    case 0x3EU:   /* TesterPresent */
      if (len != 2U) { n = Nrc(r, sid, 0x13U); break; }
      if ((q[1] & 0x7FU) != 0x00U) { n = Nrc(r, sid, 0x12U); break; }
      if (q[1] & 0x80U) return 0U;
      r[0] = 0x7EU; r[1] = 0x00U; n = 2U;
      break;

    case 0x22U:   /* ReadDataByIdentifier, co the nhieu DID */
    {
      uint8_t  tmp[32];
      uint32_t i, d, got = 0;
      if (len < 3U || ((len - 1U) & 1U)) { n = Nrc(r, sid, 0x13U); break; }
      r[0] = 0x62U; n = 1U;
      for (i = 1U; i + 1U < len; i += 2U)
      {
        uint16_t did = Get16(&q[i]);
        d = ReadDid(did, tmp, sizeof(tmp));
        if (d == 0U) continue;                     /* DID khong ho tro: bo qua DID nay */
        if (n + 2U + d > L15_UDS_RESP_MAX) { got = 0xFFFFU; break; }
        Put16(&r[n], did);
        memcpy(&r[n + 2U], tmp, d);
        n += 2U + d;
        got++;
      }
      if (got == 0xFFFFU) n = Nrc(r, sid, 0x14U); /* responseTooLong */
      else if (got == 0U) n = Nrc(r, sid, 0x31U); /* khong DID nao ho tro: requestOutOfRange */
      break;
    }
    case 0x2EU:   /* WriteDataByIdentifier */
    {
      uint16_t did;
      if (l15_session != 0x03U) { n = Nrc(r, sid, 0x7FU); break; }
      if (len < 4U) { n = Nrc(r, sid, 0x13U); break; }
      did = Get16(&q[1]);
      if (did != 0x0101U) { n = Nrc(r, sid, 0x31U); break; }
      if (len != 7U) { n = Nrc(r, sid, 0x13U); break; }
      l15_user_data = Get32(&q[3]);
      r[0] = 0x6EU; Put16(&r[1], did); n = 3U;
      break;
    }
    default:
      n = Nrc(r, sid, 0x11U);                      /* serviceNotSupported */
      break;
  }

  if (n >= 3U && r[0] == 0x7FU)
  {
    l15_uds_neg++;
    l15_last_nrc = r[2];
    /* ISO 14229-1: request functional khong tra cac NRC nay */
    if (functional && (r[2] == 0x11U || r[2] == 0x12U || r[2] == 0x31U || r[2] == 0x7EU || r[2] == 0x7FU))
      return 0U;
  }
  else if (n > 0U)
  {
    l15_uds_pos++;
  }
  return n;
}

/* ---------------- UDP 13400 ---------------- */
static void UdpSend(const uint8_t *d, uint32_t n, const ip_addr_t *dst, u16_t port)
{
  struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM);
  if (p == NULL) { l15_tx_drop++; return; }
  memcpy(p->payload, d, n);
  if (udp_sendto_if(s_udp, p, dst, port, &gnetif) != ERR_OK) l15_tx_drop++;
  pbuf_free(p);
}

static void UdpNack(uint8_t code, const ip_addr_t *dst, u16_t port)
{
  uint8_t b[DOIP_HDR_LEN + 1U];
  PutHdr(b, DOIP_VER_2012, PT_GENERIC_NACK, 1U);
  b[DOIP_HDR_LEN] = code;
  l15_generic_nack_tx++;
  l15_last_generic_nack = code;
  UdpSend(b, sizeof(b), dst, port);
}

static void SendAnnouncement(void)
{
  uint8_t b[DOIP_HDR_LEN + 32U];
  uint32_t n = BuildVehicleId(b, DOIP_VER_2012);
  UdpSend(b, n, IP_ADDR_BROADCAST, DOIP_PORT);
  l15_announce_sent++;
}

static void UdpRecv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
  uint8_t  b[DOIP_HDR_LEN + L15_UDP_MAX_PAYLOAD];
  uint8_t  tx[DOIP_HDR_LEN + 32U];
  ip_addr_t src;
  uint32_t total, n, len;
  uint16_t type;
  uint8_t  code;

  ip_addr_copy(src, *addr);                 /* addr tro vao pbuf: chep truoc khi free */
  total = p->tot_len;
  pbuf_copy_partial(p, b, (u16_t)sizeof(b), 0);
  pbuf_free(p);
  l15_udp_rx++;

  if (total < DOIP_HDR_LEN) return;         /* khong du header: bo qua */
  type = Get16(&b[2]);
  len  = Get32(&b[4]);
  if (type == PT_VEH_ANNOUNCE) return;      /* announcement cua entity khac: bo qua */

  code = HeaderCheck(b, L15_UDP_MAX_PAYLOAD, 1U);
  if (code == GNACK_NONE && total != DOIP_HDR_LEN + len) code = GNACK_INVALID_LEN;
  if (code != GNACK_NONE) { UdpNack(code, &src, port); return; }

  switch (type)
  {
    case PT_VEH_ID_REQ:
    case PT_VEH_ID_REQ_EID:
    case PT_VEH_ID_REQ_VIN:
      l15_vir_rx++;
      if (type == PT_VEH_ID_REQ_EID && memcmp(&b[DOIP_HDR_LEN], gnetif.hwaddr, 6U) != 0) return;
      if (type == PT_VEH_ID_REQ_VIN && memcmp(&b[DOIP_HDR_LEN], L15_VIN, 17U) != 0) return;
      n = BuildVehicleId(tx, ReplyVer(b[0]));
      UdpSend(tx, n, &src, port);           /* tra loi unicast ve dung cong nguon cua tester */
      break;

    case PT_POWER_MODE_REQ:
      n = PutHdr(tx, ReplyVer(b[0]), PT_POWER_MODE_RES, 1U);
      tx[n++] = 0x01U;                      /* 0x01 = ready */
      UdpSend(tx, n, &src, port);
      break;

    case PT_ENTITY_STATUS_REQ:
      n = EntityStatus_Student(&tx[DOIP_HDR_LEN], sizeof(tx) - DOIP_HDR_LEN);
      if (n == 0U) { UdpNack(GNACK_UNKNOWN_TYPE, &src, port); break; }
      PutHdr(tx, ReplyVer(b[0]), PT_ENTITY_STATUS_RES, n);
      UdpSend(tx, DOIP_HDR_LEN + n, &src, port);
      break;

    default:                                /* generic NACK tu tester: chi dem */
      break;
  }
}

/* ---------------- TCP 13400 ---------------- */
static void ParserReset(void)
{
  s_hdrFill = 0; s_payLen = 0; s_payFill = 0; s_skip = 0; s_inPayload = 0;
}

static void TcpSend(const uint8_t *d, uint32_t n)
{
  if (s_conn == NULL) return;
  if (tcp_sndbuf(s_conn) < n || tcp_write(s_conn, d, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK)
  {
    l15_tx_drop++;
    return;
  }
  tcp_output(s_conn);
}

/* Dong socket. Tra ve ERR_ABRT neu phai abort (goi tu callback thi tra tiep gia tri nay cho lwIP). */
static err_t ConnClose(uint8_t reason, uint8_t useRst)
{
  struct tcp_pcb *pcb = s_conn;
  if (pcb == NULL) return ERR_OK;
  s_conn = NULL;
  l15_tcp_state = TCP_NONE;
  l15_close_reason = reason;
  s_aliveWait = 0;
  ParserReset();
  tcp_arg(pcb, NULL);
  tcp_recv(pcb, NULL);
  tcp_err(pcb, NULL);
  if (useRst || tcp_close(pcb) != ERR_OK)
  {
    tcp_abort(pcb);
    return ERR_ABRT;
  }
  return ERR_OK;
}

static void TcpNack(uint8_t code)
{
  uint8_t b[DOIP_HDR_LEN + 1U];
  PutHdr(b, s_connVer, PT_GENERIC_NACK, 1U);
  b[DOIP_HDR_LEN] = code;
  l15_generic_nack_tx++;
  l15_last_generic_nack = code;
  TcpSend(b, sizeof(b));
}

static void DiagNack(uint16_t sa, uint16_t ta, uint8_t code)
{
  uint8_t b[DOIP_HDR_LEN + 5U];
  PutHdr(b, s_connVer, PT_DIAG_NACK, 5U);
  Put16(&b[8], ta);                     /* SA cua NACK = dia chi ma tester da gui toi */
  Put16(&b[10], sa);                    /* TA cua NACK = tester */
  b[12] = code;
  l15_diag_nack++;
  l15_diag_last_nack = code;
  TcpSend(b, sizeof(b));
}

static void HandleRoutingActivation(const uint8_t *pl)
{
  uint8_t  b[DOIP_HDR_LEN + 9U];
  uint16_t sa = Get16(&pl[0]);
  uint8_t  actType = pl[2];
  uint8_t  code;

  if (sa < L15_TESTER_SA_MIN || sa > L15_TESTER_SA_MAX)          code = RA_DENIED_UNKNOWN_SA;
  else if (actType != 0x00U && actType != 0x01U)                 code = RA_DENIED_UNSUP_TYPE;
  else if (l15_tcp_state == TCP_REGISTERED && sa != l15_tester_sa) code = RA_DENIED_SA_DIFFERENT;
  else                                                            code = RA_SUCCESS;

  PutHdr(b, s_connVer, PT_ROUTING_ACT_RES, 9U);
  Put16(&b[8], sa);                     /* logical address cua tester */
  Put16(&b[10], L15_ENTITY_LA);
  b[12] = code;
  memset(&b[13], 0, 4U);                /* reserved by ISO */
  l15_ra_last_code = code;
  TcpSend(b, sizeof(b));

  if (code == RA_SUCCESS)
  {
    l15_ra_ok++;
    l15_tester_sa = sa;
    l15_tcp_state = TCP_REGISTERED;
  }
  else
  {
    l15_ra_denied++;
    s_cbResult = ConnClose(CLOSE_RA_DENIED, 0U);
  }
}

static void HandleDiagMessage(const uint8_t *pl, uint32_t len)
{
  uint8_t  b[DOIP_HDR_LEN + 4U + L15_UDS_RESP_MAX];
  uint8_t  ack[DOIP_HDR_LEN + 5U];
  uint16_t sa = Get16(&pl[0]);
  uint16_t ta = Get16(&pl[2]);
  const uint8_t *uds = &pl[4];
  uint32_t udsLen = len - 4U, n;

  l15_diag_rx++;
  if (l15_tcp_state != TCP_REGISTERED || sa != l15_tester_sa)
  {
    DiagNack(sa, ta, DNACK_INVALID_SA);     /* chua routing activation hoac sai SA -> dong socket */
    s_cbResult = ConnClose(CLOSE_DIAG_INVALID_SA, 0U);
    return;
  }
  if (ta != L15_ENTITY_LA && ta != L15_FUNC_LA) { DiagNack(sa, ta, DNACK_UNKNOWN_TA); return; }
  if (udsLen > L15_UDS_MAX)                     { DiagNack(sa, ta, DNACK_TOO_LARGE); return; }

  /* 1) ACK: entity da nhan va se chuyen message toi ung dung chan doan */
  PutHdr(ack, s_connVer, PT_DIAG_ACK, 5U);
  Put16(&ack[8], ta);
  Put16(&ack[10], sa);
  ack[12] = 0x00U;
  TcpSend(ack, sizeof(ack));
  l15_diag_ack++;

  /* 2) UDS */
  l15_last_sid = uds[0];
  CopyBytes(l15_last_req, &l15_last_req_len, uds, udsLen);
  n = Uds(uds, udsLen, &b[DOIP_HDR_LEN + 4U], (ta == L15_FUNC_LA) ? 1U : 0U);
  if (n == 0U) return;
  CopyBytes(l15_last_resp, &l15_last_resp_len, &b[DOIP_HDR_LEN + 4U], n);
  PutHdr(b, s_connVer, PT_DIAG_MSG, 4U + n);
  Put16(&b[8], L15_ENTITY_LA);          /* tra loi luon tu dia chi vat ly cua ECU */
  Put16(&b[10], sa);
  TcpSend(b, DOIP_HDR_LEN + 4U + n);
}

static void HandleTcpMessage(uint16_t type, const uint8_t *pl, uint32_t len)
{
  s_tLastRx = HAL_GetTick();
  switch (type)
  {
    case PT_ROUTING_ACT_REQ: HandleRoutingActivation(pl); break;
    case PT_DIAG_MSG:        HandleDiagMessage(pl, len);  break;
    case PT_ALIVE_RES:
      l15_alive_rx++;
      s_aliveWait = 0;
      break;
    default: break;                     /* generic NACK tu tester */
  }
}

/* Nap tung manh byte vao bo ghep. Dung ngay neu socket bi dong. */
static void Feed(struct tcp_pcb *tpcb, const uint8_t *d, uint32_t n)
{
  while (n > 0U && s_conn == tpcb)
  {
    uint32_t k;
    if (s_skip > 0U)                    /* dang bo qua payload cua message qua lon */
    {
      k = (n < s_skip) ? n : s_skip;
      s_skip -= k; d += k; n -= k;
      continue;
    }
    if (!s_inPayload)
    {
      k = DOIP_HDR_LEN - s_hdrFill;
      if (k > n) k = n;
      memcpy(&s_hdr[s_hdrFill], d, k);
      s_hdrFill += k; d += k; n -= k;
      if (s_hdrFill < DOIP_HDR_LEN) break;   /* header bi cat giua 2 segment: cho segment sau */
      {
        uint8_t code = HeaderCheck(s_hdr, L15_TCP_MAX_PAYLOAD, 0U);
        uint32_t len = Get32(&s_hdr[4]);
        s_hdrFill = 0;
        if (code == GNACK_INCORRECT_PATTERN || code == GNACK_INVALID_LEN)
        {
          if (s_hdr[0] == DOIP_VER_2012 || s_hdr[0] == DOIP_VER_2019) s_connVer = s_hdr[0];
          TcpNack(code);
          s_cbResult = ConnClose(CLOSE_HEADER_ERR, 0U);
          return;
        }
        if (code != GNACK_NONE)         /* 0x01 / 0x02: bo message nay, giu socket */
        {
          TcpNack(code);
          s_skip = len;
          continue;
        }
        s_connVer = s_hdr[0];
        s_payLen = len;
        s_payFill = 0;
        s_inPayload = 1;
      }
    }
    if (s_inPayload)
    {
      k = s_payLen - s_payFill;
      if (k > n) k = n;
      memcpy(&s_pay[s_payFill], d, k);
      s_payFill += k; d += k; n -= k;
      if (s_payFill == s_payLen)
      {
        s_inPayload = 0;
        HandleTcpMessage(Get16(&s_hdr[2]), s_pay, s_payLen);
      }
    }
  }
}

static err_t TcpRecv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err)
{
  struct pbuf *q;

  if (p == NULL)                        /* tester gui FIN */
  {
    if (tpcb == s_conn) return ConnClose(CLOSE_PEER_FIN, 0U);
    tcp_close(tpcb);
    return ERR_OK;
  }
  tcp_recved(tpcb, p->tot_len);         /* mo lai cua so nhan */
  if (err != ERR_OK || tpcb != s_conn)
  {
    pbuf_free(p);
    return ERR_OK;
  }
  s_cbResult = ERR_OK;
  for (q = p; q != NULL && s_conn == tpcb; q = q->next)
  {
    Feed(tpcb, (const uint8_t *)q->payload, q->len);
  }
  pbuf_free(p);
  return s_cbResult;
}

static void TcpErr(void *arg, err_t err)
{
  /* pcb da bi lwIP giai phong: chi xoa trang thai, khong goi ham tcp_* nao */
  (void)err;
  s_conn = NULL;
  l15_tcp_state = TCP_NONE;
  l15_close_reason = CLOSE_TCP_ERR;
  s_aliveWait = 0;
  ParserReset();
}

static err_t TcpAccept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
  if (err != ERR_OK || newpcb == NULL) return ERR_VAL;
  if (s_conn != NULL)
  {
    /* Chi co 1 socket. ISO 13400 se alive check socket cu truoc; ban don gian tu choi luon. */
    l15_tcp_rejected++;
    return ERR_MEM;                     /* lwIP se tcp_abort() pcb moi (gui RST) */
  }
  s_conn = newpcb;
  tcp_arg(newpcb, NULL);
  tcp_recv(newpcb, TcpRecv);
  tcp_err(newpcb, TcpErr);
  tcp_nagle_disable(newpcb);
  ParserReset();
  s_connVer = DOIP_VER_2012;
  l15_tcp_state = TCP_SOCKET_INIT;
  l15_tester_sa = 0;
  l15_tcp_accepts++;
  s_tConn = HAL_GetTick();
  s_tLastRx = s_tConn;
  return ERR_OK;
}

static void SendAliveCheck(void)
{
  uint8_t b[DOIP_HDR_LEN];
  if (s_conn == NULL) return;
  PutHdr(b, s_connVer, PT_ALIVE_REQ, 0U);
  TcpSend(b, sizeof(b));
  l15_alive_tx++;
  s_aliveWait = 1;
  s_tAlive = HAL_GetTick();
}

static void ResetStats(void)
{
  l15_announce_sent = 0; l15_udp_rx = 0; l15_vir_rx = 0; l15_tcp_accepts = 0; l15_tcp_rejected = 0;
  l15_ra_ok = 0; l15_ra_denied = 0; l15_diag_rx = 0; l15_diag_ack = 0; l15_diag_nack = 0;
  l15_uds_pos = 0; l15_uds_neg = 0; l15_generic_nack_tx = 0; l15_alive_tx = 0; l15_alive_rx = 0;
  l15_tx_drop = 0;
}

/* ---------------- API bai hoc ---------------- */
void L15_Init(void)
{
  struct tcp_pcb *pcb;

  s_rng = HAL_GetTick() ^ ((uint32_t)gnetif.hwaddr[5] << 16) ^ 0xA5A5U;

  s_udp = udp_new();
  if (s_udp != NULL)
  {
    udp_bind(s_udp, IP_ADDR_ANY, DOIP_PORT);
    udp_recv(s_udp, UdpRecv, NULL);
  }

  pcb = tcp_new();
  if (pcb != NULL)
  {
    if (tcp_bind(pcb, IP_ADDR_ANY, DOIP_PORT) == ERR_OK)
    {
      s_listen = tcp_listen(pcb);       /* tra ve pcb listen moi, pcb cu da duoc giai phong */
      if (s_listen != NULL) tcp_accept(s_listen, TcpAccept);
    }
    else
    {
      tcp_close(pcb);
    }
  }
}

void L15_MainFunction(void)
{
  uint32_t now = HAL_GetTick();
  uint32_t ip = ip4_addr_get_u32(netif_ip4_addr(&gnetif));
  uint8_t  bound = (netif_is_up(&gnetif) && netif_is_link_up(&gnetif) && ip != 0U) ? 1U : 0U;
  uint32_t cmd = l15_cmd;

  /* 1) Vehicle announcement khi vua co IP (hoac IP doi) */
  if (bound && ip != s_prevIp)
  {
    s_annLeft = A_DOIP_ANNOUNCE_NUM;
    s_annNext = now + (Rand() % A_DOIP_ANNOUNCE_WAIT_MS);
    l15_ip[0] = (uint8_t)ip; l15_ip[1] = (uint8_t)(ip >> 8);
    l15_ip[2] = (uint8_t)(ip >> 16); l15_ip[3] = (uint8_t)(ip >> 24);
  }
  if (!bound && s_prevIp != 0U)
  {
    s_annLeft = 0;
    (void)ConnClose(CLOSE_IP_LOST, 1U);
  }
  s_prevIp = bound ? ip : 0U;
  l15_ip_bound = bound;

  if (bound && s_annLeft > 0U && (int32_t)(now - s_annNext) >= 0)
  {
    SendAnnouncement();
    s_annLeft--;
    s_annNext = now + A_DOIP_ANNOUNCE_INTERVAL_MS;
  }

  /* 2) Bo dem thoi gian cua socket TCP */
  if (s_conn != NULL)
  {
    if (l15_tcp_state == TCP_SOCKET_INIT && (now - s_tConn) > T_TCP_INITIAL_INACT_MS)
      (void)ConnClose(CLOSE_INITIAL_INACT, 0U);
    else if (l15_tcp_state == TCP_REGISTERED && (now - s_tLastRx) > l15_general_inactivity_ms)
      (void)ConnClose(CLOSE_GENERAL_INACT, 0U);
    else if (s_aliveWait && (now - s_tAlive) > T_TCP_ALIVE_CHECK_MS)
      (void)ConnClose(CLOSE_ALIVE_TIMEOUT, 0U);
  }

  /* 3) S3 server: het 5 s khong co request UDS -> ve default session */
  if (l15_session != 0x01U && (now - s_tLastUds) > UDS_S3_SERVER_MS) l15_session = 0x01U;

  /* 4) Lenh tu debugger */
  if (cmd != 0U)
  {
    switch (cmd)
    {
      case 1: s_annLeft = A_DOIP_ANNOUNCE_NUM; s_annNext = now; break;
      case 2: SendAliveCheck(); break;
      case 3: (void)ConnClose(CLOSE_CMD, 0U); break;
      case 4: (void)ConnClose(CLOSE_CMD, 1U); break;
      case 5: ResetStats(); break;
      case 6: l15_session = 0x01U; break;
      default: break;
    }
    l15_cmd = 0;
  }
}
