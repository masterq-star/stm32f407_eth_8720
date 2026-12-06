/*
 * l07_dhcp.c - Bai 07: DHCP, IP tinh va xu ly rot link.
 * Ly thuyet: docs/lesson07-dhcp-link.html, muc 8 la bai tap code, muc 9 la bai tap tren mach.
 *
 * Bien xem trong Live Expressions:
 *   l07_dhcp_state      : dhcp->state cua lwIP 2.1.2 (lwip/prot/dhcp.h)
 *                           0=OFF 1=REQUESTING 2=INIT 3=REBOOTING 4=REBINDING 5=RENEWING
 *                           6=SELECTING 7=INFORMING 8=CHECKING 10=BOUND 12=BACKING_OFF
 *   l07_state_hist[16]  : 16 trang thai gan nhat (vong tron), l07_hist_idx = o se ghi tiep
 *   l07_dhcp_tries      : so lan gui lai trong trang thai hien tai
 *   l07_xid             : transaction ID cua goi DHCP gan nhat (Hex)
 *   l07_ip[4], l07_mask[4], l07_gw[4] : dia chi dang gan tren gnetif
 *   l07_server[4]       : DHCP server da cap lease (option 54)
 *   l07_lease_s, l07_t1_s, l07_t2_s   : thoi gian server cho (giay): lease, T1 (renew), T2 (rebind)
 *   l07_since_ack_s     : so giay tu lan vao BOUND gan nhat (do bang HAL_GetTick)
 *   l07_t1_left_s, l07_t2_left_s, l07_lease_left_s : con bao nhieu giay toi T1 / T2 / het lease
 *   l07_lwip_t1_min, l07_lwip_t2_min, l07_lwip_lease_used_min : bo dem phut ben trong lwIP
 *   l07_link_up         : 1 = netif co co LINK_UP
 *   l07_link_up_cnt, l07_link_down_cnt : dem qua link callback cua lwIP
 *   l07_state_at_linkup : dhcp->state ngay sau netif_set_link_up (thuong la 3 = REBOOTING)
 *   l07_bound_cnt       : so lan vao BOUND (moi lan ACK: lan dau, renew, rebind, reboot)
 *   l07_bind_time_ms    : tu luc link len / ra lenh start toi luc BOUND
 *   l07_wait_bound_s    : so giay dang cho ma chua BOUND (0 khi da BOUND hoac khong dung DHCP)
 *   l07_mode            : 0 = DHCP, 1 = IP tinh (lenh 4), 2 = IP tinh du phong (bai tap TODO)
 *   l07_fix_off_on_linkup : 1 = khi link len ma DHCP dang OFF thi tu goi dhcp_start (mac dinh 1)
 *   l07_recover_cnt     : so lan co che tren da cuu DHCP
 *   l07_last_err        : err_t cua lenh gan nhat (0 = ERR_OK, -16 = ERR_ARG ...)
 *
 * l07_cmd (ghi so, tu ve 0 khi xong):
 *   1 = dhcp_release_and_stop(): gui DHCPRELEASE, xoa IP, state -> 0 (OFF)
 *       (trong 2.1.2, dhcp_release() va dhcp_stop() deu goi ham nay)
 *   2 = dhcp_start(): bat dau lai tu DISCOVER (luu y: IP cu van giu cho toi khi BOUND moi)
 *   3 = dhcp_renew(): gui REQUEST unicast toi server ngay (chi khi dang co lease)
 *   4 = chuyen sang IP tinh 192.168.0.200/24, gw 192.168.0.1 (dung DHCP truoc)
 *   5 = quay ve DHCP: xoa IP roi dhcp_start()
 *   6 = dhcp_network_changed(): gia lap vua cam lai cap -> REBOOTING (khong can rut cap)
 *   7 = xoa cac bo dem
 *  99 = cham lai cac bai tap code phan offline (xem khu vuc BAI TAP CODE ben duoi)
 *
 * Bai tap code (docs muc 8): them vao Live Expressions
 *   l07_ex[6]    : ket qua tung bai 0 chua chay, 1 DAT, 2 SAI, 3 con TODO
 *   l07_ex_done  : so bai DAT
 *   l07_rx_dhcp_cnt, l07_rx_type, l07_rx_type_name : goi DHCP tu server gui cho board (giai bang code 7.1, code 7.2)
 *   l07_rx_lease_s, l07_rx_server[4] : option 51 / 54 cua goi OFFER/ACK gan nhat (code 7.2)
 *   l07_ex_dhcp_live  : so lan option ban doc khop voi gia tri lwIP luu khi vao BOUND
 *   l07_ex_phase, l07_ex_lease_live : pha cua lease do code 7.3 tinh (0 BOUND, 1 RENEW, 2 REBIND, 3 HET) / so lan khop
 *   l07_net[4], l07_bcast[4], l07_ex_net_live : dia chi mang / broadcast do code 7.4 tinh tu IP hien tai
 *   l07_ex_link_live  : so lan code 7.5 du doan dung trang thai sau link len / lenh 6
 *   l07_ex_fb_note    : code 7.6 vi sao chua DAT (1 = qua han ma chua du phong, 2 = IP du phong sai,
 *                       3 = du phong qua som, 4 = da BOUND ma l07_mode van la 2)
 */
#include "l07_dhcp.h"
#include "main.h"
#include "exercise.h"
#include "lwip/netif.h"
#include "lwip/dhcp.h"
#include "lwip/prot/dhcp.h"
#include "lwip/prot/ethernet.h"
#include "lwip/prot/ip.h"
#include "lwip/prot/ip4.h"
#include "lwip/prot/udp.h"
#include "lwip/ip4_addr.h"
#include "lwip/def.h"
#include <string.h>

extern struct netif gnetif;

/* ===================== BAI TAP CODE ===================== */
/*
 * Co 6 bai tap, tu de den kho. Ham con TODO tra ve gia tri "chua lam" (EX_UNIMPL_I32 = -1,
 * EX_UNIMPL_U32, hoac NULL) de bo cham bao 3 (TODO) chu khong bao SAI.
 * Nap code, them l07_ex va l07_ex_done vao Live Expressions. Sua xong: nap lai hoac ghi l07_cmd = 99.
 *
 *   l07_ex[0]  code 7.1  Ex_DhcpCheckHeader + Ex_DhcpTypeName   offline + online (goi DHCP that)
 *   l07_ex[1]  code 7.2  Ex_DhcpFindOption                      offline + online (so voi lwIP khi BOUND)
 *   l07_ex[2]  code 7.3  Ex_DhcpTimers                          offline + online (so voi struct dhcp)
 *   l07_ex[3]  code 7.4  Ex_IpCheckOffer                        offline + online (IP dang gan tren gnetif)
 *   l07_ex[4]  code 7.5  Ex_DhcpOnLink                          offline + online (lenh 6, rut/cam cap)
 *   l07_ex[5]  code 7.6  FallbackTask (TODO bai 7.6 tren mach)  online
 *
 * Moi so nhieu byte trong goi DHCP la big-endian (network order).
 */
#define L07_ERR_SHORT   (-2)
#define L07_ERR_FORMAT  (-3)
#define L07_ERR_COOKIE  (-4)

/* ---------------- code 7.1 (co ban): kiem tra phan dau goi DHCP va ten loai goi ----------------
 * Ex_DhcpCheckHeader(msg, len): msg = byte dau cua goi DHCP (truong op), len = so byte.
 *   Tra 0 neu hop le. Kiem tra THEO THU TU:
 *     len < 240 (236 byte BOOTP + 4 byte cookie)        -> L07_ERR_SHORT
 *     op khong phai 1/2, htype != 1 hoac hlen != 6      -> L07_ERR_FORMAT
 *     4 byte o offset 236 khac 63 82 53 63 (magic)      -> L07_ERR_COOKIE
 * Ex_DhcpTypeName(t): gia tri option 53 -> "DISCOVER", "OFFER", "REQUEST", "DECLINE", "ACK", "NAK",
 *   "RELEASE", "INFORM" (1..8); gia tri khac -> "?".  Con TODO: tra NULL.
 * Goi y: DHCP_MAGIC_COOKIE (lwip/prot/dhcp.h) = 0x63825363UL.
 * Xem : l07_ex[0]; khi DAT, l07_rx_type_name hien ten goi server vua gui.
 */
static int32_t Ex_DhcpCheckHeader(const uint8_t *msg, uint32_t len)
{
  /* TODO code 7.1a: viet code o day */
  (void)msg; (void)len;
  return EX_UNIMPL_I32;
}

static const char *Ex_DhcpTypeName(uint32_t type)
{
  /* TODO code 7.1b: viet code o day */
  (void)type;
  return NULL;
}

/* ---------------- code 7.2 (trung binh): tim mot option trong chuoi TLV ----------------
 * Vao : opt = byte dau tien SAU magic cookie, len = so byte cua vung option, code = ma can tim.
 * Ra  : tra ve do dai gia tri (0..255) va *val = con tro toi byte gia tri dau tien.
 *       Khong tim thay (gap 255 = END, het vung, hoac code la 0/255) -> L07_ERR_SHORT (-2)
 *       Hong: thieu byte do dai, hoac gia tri vuot qua len         -> L07_ERR_FORMAT (-3)
 * Luat: 0 = PAD dai dung 1 byte (khong co byte do dai). 255 = END: dung, phan sau bo qua.
 *       Gap dung ma can tim truoc cho hong thi tra ve ngay.
 * Xem : l07_ex[1]; khi DAT, l07_rx_lease_s / l07_rx_server la option 51 / 54 cua goi that.
 */
static int32_t Ex_DhcpFindOption(const uint8_t *opt, uint32_t len, uint8_t code, const uint8_t **val)
{
  /* TODO code 7.2: viet code o day */
  (void)opt; (void)len; (void)code; (void)val;
  return EX_UNIMPL_I32;
}

/* ---------------- code 7.3 (trung binh): T1, T2 va thoi gian con lai ----------------
 * Vao : lease = option 51 (giay), t1Opt / t2Opt = option 58 / 59 (0 = server khong gui),
 *       since = so giay tu luc nhan ACK.
 * Ra  : dien *out, tra ve pha hien tai: 0 = BOUND (since < T1), 1 = RENEWING (< T2), 2 = REBINDING (< lease),
 *       3 = het lease.
 *   t1 = t1Opt neu co, khong thi lease / 2;  t2 = t2Opt neu co, khong thi lease * 7 / 8 (giong lwIP)
 *   t1Min, t2Min, leaseMin = so phut lwIP dat cho bo dem trong dhcp_bind(): (giay + 30) / 60,
 *                            toi thieu 1, toi da 0xFFFF
 *   t1Left, t2Left, leaseLeft = giay con lai toi moc, khong am (da qua thi 0)
 *   lease = 0xFFFFFFFF (vo han): t1, t2 va moi *Left = 0xFFFFFFFF, moi *Min = 0, pha 0.
 * Con TODO: tra EX_UNIMPL_U32.
 * Xem : l07_ex[2]; khi DAT, l07_ex_phase hien pha cua lease that.
 */
typedef struct
{
  uint32_t t1, t2;
  uint32_t t1Min, t2Min, leaseMin;
  uint32_t t1Left, t2Left, leaseLeft;
} L07_Timers_t;

static uint32_t Ex_DhcpTimers(uint32_t lease, uint32_t t1Opt, uint32_t t2Opt, uint32_t since, L07_Timers_t *out)
{
  /* TODO code 7.3: viet code o day */
  (void)lease; (void)t1Opt; (void)t2Opt; (void)since; (void)out;
  return EX_UNIMPL_U32;
}

/* ---------------- code 7.4 (trung binh): dia chi mang, broadcast va kiem tra IP duoc cap ----------------
 * Vao : ip, mask, gw dang so 32 bit THU TU CPU (192.168.0.110 = 0xC0A8006E). gw = 0 nghia la khong co gateway.
 * Ra  : *net = ip & mask, *bcast = net | ~mask (dien khi mask hop le), tra ve:
 *        0  hop le
 *       -2  mask khong hop le: = 0, cac bit 1 khong lien tuc tu trai, hoac prefix > /30
 *       -3  ip trung dia chi mang hoac broadcast
 *       -4  gw != 0 nhung khac mang, trung ip, trung dia chi mang hoac broadcast
 * Goi y: mask hop le <=> inv = ~mask co dang 0..011..1, tuc (inv & (inv + 1)) == 0.
 * Xem : l07_ex[3]; khi DAT, l07_net / l07_bcast tinh tu IP dang gan va doi chieu voi lwIP.
 */
static int32_t Ex_IpCheckOffer(uint32_t ip, uint32_t mask, uint32_t gw, uint32_t *net, uint32_t *bcast)
{
  /* TODO code 7.4: viet code o day */
  (void)ip; (void)mask; (void)gw; (void)net; (void)bcast;
  return EX_UNIMPL_I32;
}

/* ---------------- code 7.5 (nang cao): lwIP lam gi voi DHCP khi link thay doi ----------------
 * Vao : state = dhcp->state ngay TRUOC su kien, linkUp = 1 link vua len / 0 link vua mat,
 *       fixOff = gia tri l07_fix_off_on_linkup.
 * Ra  : hanh dong (muc 5 cua docs, ham dhcp_network_changed() trong dhcp.c):
 *       L07_ACT_NONE     : khong lam gi (link mat: lwIP 2.1.2 khong dong toi DHCP; hoac state OFF ma fixOff = 0;
 *                          hoac state > 12 la gia tri khong hop le)
 *       L07_ACT_REBOOT   : BOUND, RENEWING, REBINDING, REBOOTING -> dhcp_reboot() (state 3)
 *       L07_ACT_DISCOVER : cac state con lai tu 1 toi 12 -> dhcp_discover() (state 6)
 *       L07_ACT_START    : state OFF va fixOff = 1 -> module goi dhcp_start() (cach sua cai bay muc 5)
 * Con TODO: tra EX_UNIMPL_U32.
 * Xem : l07_ex[4]; khi DAT, module dung chinh ham nay de quyet dinh cuu DHCP luc link len.
 */
#define L07_ACT_NONE      0U
#define L07_ACT_REBOOT    1U
#define L07_ACT_DISCOVER  2U
#define L07_ACT_START     3U

static uint32_t Ex_DhcpOnLink(uint32_t state, uint32_t linkUp, uint32_t fixOff)
{
  /* TODO code 7.5: viet code o day (dung cac hang DHCP_STATE_xxx trong lwip/prot/dhcp.h) */
  (void)state; (void)linkUp; (void)fixOff;
  return EX_UNIMPL_U32;
}

/* ---------------- code 7.6 (nang cao): IP du phong ----------------
 * Chinh la ham FallbackTask() ben duoi (TODO bai 7.6 tren mach). Bo cham theo doi l07_mode, IP tren gnetif
 * va dhcp->state: DAT khi het l07_fallback_after_s giay chua BOUND thi l07_mode = 2 voi IP 192.168.0.200.
 * Neu sau do DHCP vao BOUND ma l07_mode van la 2 qua 2 s thi SAI.
 */
/* =================== HET BAI TAP CODE =================== */

/* Cau hinh IP tinh cho lenh 4 va cho bai tap fallback */
#define L07_STATIC_IP(a)   IP4_ADDR((a), 192, 168, 0, 200)
#define L07_STATIC_MASK(a) IP4_ADDR((a), 255, 255, 255, 0)
#define L07_STATIC_GW(a)   IP4_ADDR((a), 192, 168, 0, 1)

enum { MODE_DHCP = 0, MODE_STATIC = 1, MODE_FALLBACK = 2 };

volatile uint32_t l07_dhcp_state = 0;
volatile uint8_t  l07_state_hist[16] = {0};
volatile uint32_t l07_hist_idx = 0;
volatile uint32_t l07_dhcp_tries = 0;
volatile uint32_t l07_xid = 0;
volatile uint8_t  l07_ip[4] = {0}, l07_mask[4] = {0}, l07_gw[4] = {0}, l07_server[4] = {0};
volatile uint32_t l07_lease_s = 0, l07_t1_s = 0, l07_t2_s = 0;
volatile uint32_t l07_since_ack_s = 0;
volatile uint32_t l07_t1_left_s = 0, l07_t2_left_s = 0, l07_lease_left_s = 0;
volatile uint32_t l07_lwip_t1_min = 0, l07_lwip_t2_min = 0, l07_lwip_lease_used_min = 0;
volatile uint32_t l07_link_up = 0;
volatile uint32_t l07_link_up_cnt = 0, l07_link_down_cnt = 0;
volatile uint32_t l07_state_at_linkup = 0;
volatile uint32_t l07_bound_cnt = 0;
volatile uint32_t l07_bind_time_ms = 0;
volatile uint32_t l07_wait_bound_s = 0;
volatile uint32_t l07_mode = MODE_DHCP;
volatile uint32_t l07_fix_off_on_linkup = 1;
volatile uint32_t l07_recover_cnt = 0;
volatile int32_t  l07_last_err = 0;
volatile uint32_t l07_cmd = 0;

/* Bai tap: so giay cho BOUND truoc khi dung IP du phong */
volatile uint32_t l07_fallback_after_s = 15;

static netif_status_callback_fn s_prevLinkCb = NULL;
static uint32_t s_prevState = 0xFF;
static uint32_t s_tBound = 0;        /* moc vao BOUND gan nhat */
static uint32_t s_tWait = 0;         /* moc bat dau cho BOUND (link len hoac lenh start), 0 = khong do */
static volatile uint8_t s_linkUpEvent = 0;  /* link callback bao cho MainFunction */
static uint32_t s_stateBeforeLink = 0xFF;  /* dhcp->state o vong lap truoc su kien link len (bai tap code 7.5) */
static uint32_t s_tick = 0;

static void CopyAddr(volatile uint8_t *dst, const ip4_addr_t *a)
{
  dst[0] = ip4_addr1(a); dst[1] = ip4_addr2(a);
  dst[2] = ip4_addr3(a); dst[3] = ip4_addr4(a);
}

static struct dhcp *Dhcp(void)
{
  return netif_dhcp_data(&gnetif);   /* NULL neu chua ai goi dhcp_start */
}

static uint32_t DhcpState(void)
{
  struct dhcp *d = Dhcp();
  return d ? d->state : 0U;
}

/* ================================================================== */
/*                  Bo cham bai tap code (khong can sua)               */
/* ================================================================== */

#define L07_EX_N  6U

volatile uint8_t  l07_ex[EX_MAX];
volatile uint8_t  l07_ex_done = 0;
volatile uint32_t l07_rx_dhcp_cnt = 0;
volatile uint8_t  l07_rx_type = 0;
const char * volatile l07_rx_type_name = "";
volatile uint32_t l07_rx_lease_s = 0;
volatile uint8_t  l07_rx_server[4] = {0};
volatile uint32_t l07_ex_dhcp_live = 0;
volatile uint32_t l07_ex_phase = 0, l07_ex_lease_live = 0;
volatile uint8_t  l07_net[4] = {0}, l07_bcast[4] = {0};
volatile uint32_t l07_ex_net_live = 0;
volatile uint32_t l07_ex_link_live = 0;
volatile uint8_t  l07_ex_fb_note = 0;

static netif_input_fn s_prevInput = NULL;
/* option cua goi ACK gan nhat gui cho board (do ham cua nguoi hoc doc), doi chieu khi vao BOUND */
static uint8_t  s_ackValid = 0, s_ackHasLease = 0, s_ackHasServer = 0, s_ackHasMask = 0;
static uint32_t s_ackLease = 0, s_ackServer = 0, s_ackMask = 0;   /* server, mask: network order */
static uint32_t s_fbPrevMode = 0;
static uint32_t s_fbBoundTick = 0;   /* luc thay BOUND khi l07_mode van la 2 (0 = khong) */

static void ExUpdateDone(void)
{
  l07_ex_done = Ex_CountPass(l07_ex, L07_EX_N);
}

static void ExSetFrom(volatile uint8_t *slot, int r)
{
  Ex_Set(slot, r < 0, r > 0);
}

static uint32_t Be32(const uint8_t *b)
{
  return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
}

/* ---- code 7.1 ---- */
typedef struct { uint16_t idx; uint8_t val; uint16_t idx2; uint8_t val2; uint16_t len; int8_t ret; } L07_HdrVec_t;
static const L07_HdrVec_t kHdrVec[] =
{
  { 0, 2, 0, 2, 244,  0 },    /* BOOTREPLY hop le */
  { 0, 1, 0, 1, 244,  0 },    /* BOOTREQUEST hop le */
  { 0, 2, 0, 2, 239, -2 },    /* ngan hon 240 byte */
  { 0, 3, 0, 3, 244, -3 },    /* op = 3 */
  { 1, 6, 1, 6, 244, -3 },    /* htype = 6 */
  { 2, 16, 2, 16, 244, -3 },  /* hlen = 16 */
  { 239, 0x64, 239, 0x64, 244, -4 },  /* cookie 63 82 53 64 */
  { 0, 0, 239, 0x64, 244, -3 },       /* op sai VA cookie sai: loi op duoc kiem truoc */
};
static const char *const kTypeName[] = { "?", "DISCOVER", "OFFER", "REQUEST", "DECLINE", "ACK", "NAK", "RELEASE", "INFORM" };

static int ExCheckHdr(void)
{
  static uint8_t m[244];
  for (uint32_t i = 0; i < sizeof(kHdrVec) / sizeof(kHdrVec[0]); i++)
  {
    memset(m, 0, sizeof(m));
    m[0] = 2; m[1] = 1; m[2] = 6;
    m[236] = 0x63; m[237] = 0x82; m[238] = 0x53; m[239] = 0x63;
    m[240] = 53; m[241] = 1; m[242] = 5; m[243] = 255;
    m[kHdrVec[i].idx] = kHdrVec[i].val;
    m[kHdrVec[i].idx2] = kHdrVec[i].val2;
    int32_t r = Ex_DhcpCheckHeader(m, kHdrVec[i].len);
    if (r == EX_UNIMPL_I32) return -1;
    if (r != kHdrVec[i].ret) return 0;
  }
  static const uint8_t types[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 255 };
  for (uint32_t i = 0; i < sizeof(types); i++)
  {
    const char *n = Ex_DhcpTypeName(types[i]);
    if (n == NULL) return -1;
    const char *e = (types[i] <= 8U) ? kTypeName[types[i]] : "?";
    if (strcmp(n, e) != 0) return 0;
  }
  return 1;
}

/* ---- code 7.2 ---- */
static const uint8_t kOptAck[]   = { 53,1,5, 54,4,192,168,0,1, 51,4,0,0,0x0E,0x10, 1,4,255,255,255,0, 3,4,192,168,0,1, 255 };
static const uint8_t kOptPad[]   = { 0, 0, 0, 53,1,1, 0, 255 };      /* 3 byte PAD (so le) */
static const uint8_t kOptAfter[] = { 53,1,2, 255, 51,4,0,0,0,60 };   /* option sau END phai bi bo qua */
static const uint8_t kOptNoLen[] = { 53,1,5, 51 };                   /* thieu byte do dai */
static const uint8_t kOptShort[] = { 53,1,5, 51,4,0,0 };             /* gia tri vuot qua vung option */
static const uint8_t kOptNoEnd[] = { 53,1,5 };                       /* het vung, khong co END */
static const uint8_t kOptZero[]  = { 80,0, 53,1,3, 255 };            /* option dai 0 (rapid commit) */
typedef struct { const uint8_t *b; uint8_t n; uint8_t code; int8_t ret; int8_t off; } L07_OptVec_t;
static const L07_OptVec_t kOptVec[] =
{
  { kOptAck, sizeof(kOptAck), 53, 1, 2 },   { kOptAck, sizeof(kOptAck), 54, 4, 5 },
  { kOptAck, sizeof(kOptAck), 51, 4, 11 },  { kOptAck, sizeof(kOptAck), 1, 4, 17 },
  { kOptAck, sizeof(kOptAck), 3, 4, 23 },   { kOptAck, sizeof(kOptAck), 6, -2, -1 },
  { kOptPad, sizeof(kOptPad), 53, 1, 5 },   { kOptPad, sizeof(kOptPad), 0, -2, -1 },
  { kOptAfter, sizeof(kOptAfter), 51, -2, -1 }, { kOptAfter, sizeof(kOptAfter), 53, 1, 2 },
  { kOptNoLen, sizeof(kOptNoLen), 53, 1, 2 },   { kOptNoLen, sizeof(kOptNoLen), 51, -3, -1 },
  { kOptShort, sizeof(kOptShort), 51, -3, -1 }, { kOptNoEnd, sizeof(kOptNoEnd), 54, -2, -1 },
  { kOptZero, sizeof(kOptZero), 80, 0, 2 },     { kOptZero, sizeof(kOptZero), 53, 1, 4 },
  { kOptAck, sizeof(kOptAck), 255, -2, -1 },    { kOptAck, 0, 53, -2, -1 },   /* vung rong */
};

static int ExCheckOpt(void)
{
  for (uint32_t i = 0; i < sizeof(kOptVec) / sizeof(kOptVec[0]); i++)
  {
    const uint8_t *v = NULL;
    int32_t r = Ex_DhcpFindOption(kOptVec[i].b, kOptVec[i].n, kOptVec[i].code, &v);
    if (r == EX_UNIMPL_I32) return -1;
    if (r != kOptVec[i].ret) return 0;
    if ((r >= 0) && (v != kOptVec[i].b + kOptVec[i].off)) return 0;
  }
  return 1;
}

/* ---- code 7.3 ---- */
typedef struct { uint32_t lease, t1o, t2o, since, phase; L07_Timers_t o; } L07_TmrVec_t;
static const L07_TmrVec_t kTmrVec[] =
{
  { 3600UL, 0UL, 0UL, 0UL, 0, { 1800UL, 3150UL, 30U, 53U, 60U, 1800UL, 3150UL, 3600UL } },
  { 3600UL, 0UL, 0UL, 2000UL, 1, { 1800UL, 3150UL, 30U, 53U, 60U, 0UL, 1150UL, 1600UL } },
  { 7200UL, 3000UL, 6000UL, 6500UL, 2, { 3000UL, 6000UL, 50U, 100U, 120U, 0UL, 0UL, 700UL } },
  { 100UL, 0UL, 0UL, 100UL, 3, { 50UL, 87UL, 1U, 1U, 2U, 0UL, 0UL, 0UL } },
  { 20UL, 0UL, 0UL, 5UL, 0, { 10UL, 17UL, 1U, 1U, 1U, 5UL, 12UL, 15UL } },          /* duoi 1 phut: toi thieu 1 */
  { 4000000UL, 0UL, 0UL, 3600UL, 0, { 2000000UL, 3500000UL, 33333U, 58333U, 65535U, 1996400UL, 3496400UL, 3996400UL } },
  { 0xFFFFFFFFUL, 0UL, 0UL, 12345UL, 0, { 0xFFFFFFFFUL, 0xFFFFFFFFUL, 0U, 0U, 0U, 0xFFFFFFFFUL, 0xFFFFFFFFUL, 0xFFFFFFFFUL } },
  { 86400UL, 0UL, 0UL, 80000UL, 2, { 43200UL, 75600UL, 720U, 1260U, 1440U, 0UL, 0UL, 6400UL } },
};

static int ExCheckTmr(void)
{
  for (uint32_t i = 0; i < sizeof(kTmrVec) / sizeof(kTmrVec[0]); i++)
  {
    const L07_TmrVec_t *v = &kTmrVec[i];
    L07_Timers_t o;
    memset(&o, 0xA5, sizeof(o));
    uint32_t ph = Ex_DhcpTimers(v->lease, v->t1o, v->t2o, v->since, &o);
    if (ph == EX_UNIMPL_U32) return -1;
    if ((ph != v->phase) || (memcmp(&o, &v->o, sizeof(o)) != 0)) return 0;
  }
  return 1;
}

/* ---- code 7.4 ---- */
typedef struct { uint32_t ip, mask, gw; int32_t ret; uint32_t net, bcast; } L07_NetVec_t;
static const L07_NetVec_t kNetVec[] =
{
  { 0xC0A8006EUL, 0xFFFFFF00UL, 0xC0A80001UL,  0, 0xC0A80000UL, 0xC0A800FFUL },  /* 192.168.0.110/24 gw .1 */
  { 0xC0A8006EUL, 0xFFFF00FFUL, 0xC0A80001UL, -2, 0, 0 },                        /* mask khong lien tuc */
  { 0xC0A8006EUL, 0x00000000UL, 0x00000000UL, -2, 0, 0 },                        /* mask 0 */
  { 0xC0A8006EUL, 0xFFFFFFFEUL, 0x00000000UL, -2, 0, 0 },                        /* /31 */
  { 0xC0A80000UL, 0xFFFFFF00UL, 0xC0A80001UL, -3, 0xC0A80000UL, 0xC0A800FFUL },  /* ip = dia chi mang */
  { 0xC0A800FFUL, 0xFFFFFF00UL, 0xC0A80001UL, -3, 0xC0A80000UL, 0xC0A800FFUL },  /* ip = broadcast */
  { 0xC0A8006EUL, 0xFFFFFF00UL, 0xC0A80101UL, -4, 0xC0A80000UL, 0xC0A800FFUL },  /* gw khac mang */
  { 0xC0A8006EUL, 0xFFFFFF00UL, 0xC0A8006EUL, -4, 0xC0A80000UL, 0xC0A800FFUL },  /* gw = ip */
  { 0xC0A8006EUL, 0xFFFFFF00UL, 0xC0A800FFUL, -4, 0xC0A80000UL, 0xC0A800FFUL },  /* gw = broadcast */
  { 0xC0A8006EUL, 0xFFFFFF00UL, 0x00000000UL,  0, 0xC0A80000UL, 0xC0A800FFUL },  /* khong co gw */
  { 0x0A010203UL, 0xFFFFF000UL, 0x0A010001UL,  0, 0x0A010000UL, 0x0A010FFFUL },  /* 10.1.2.3/20 */
  { 0xAC100505UL, 0xFFFFFFFCUL, 0xAC100506UL,  0, 0xAC100504UL, 0xAC100507UL },  /* /30 */
  { 0xAC100504UL, 0xFFFFFFFCUL, 0xAC100506UL, -3, 0xAC100504UL, 0xAC100507UL },
};

static int ExCheckNet(void)
{
  for (uint32_t i = 0; i < sizeof(kNetVec) / sizeof(kNetVec[0]); i++)
  {
    const L07_NetVec_t *v = &kNetVec[i];
    uint32_t net = 0x11111111UL, bc = 0x22222222UL;
    int32_t r = Ex_IpCheckOffer(v->ip, v->mask, v->gw, &net, &bc);
    if (r == EX_UNIMPL_I32) return -1;
    if (r != v->ret) return 0;
    if ((r != L07_ERR_SHORT) && ((net != v->net) || (bc != v->bcast))) return 0;
  }
  return 1;
}

/* ---- code 7.5 ---- */
typedef struct { uint8_t state, up, fix, act; } L07_LinkVec_t;
static const L07_LinkVec_t kLinkVec[] =
{
  { 10, 0, 0, 0 }, { 10, 0, 1, 0 }, { 0, 0, 1, 0 },                 /* link mat: lwIP khong lam gi */
  { 10, 1, 0, 1 }, { 5, 1, 0, 1 }, { 4, 1, 0, 1 }, { 3, 1, 1, 1 },  /* co lease -> REBOOT */
  { 0, 1, 0, 0 }, { 0, 1, 1, 3 },                                   /* OFF: "stay off" hoac module cuu */
  { 2, 1, 0, 2 }, { 6, 1, 0, 2 }, { 1, 1, 0, 2 }, { 8, 1, 1, 2 }, { 12, 1, 0, 2 }, { 7, 1, 0, 2 },
  { 13, 1, 0, 0 },                                                  /* state khong hop le */
};

static int ExCheckLink(void)
{
  for (uint32_t i = 0; i < sizeof(kLinkVec) / sizeof(kLinkVec[0]); i++)
  {
    uint32_t a = Ex_DhcpOnLink(kLinkVec[i].state, kLinkVec[i].up, kLinkVec[i].fix);
    if (a == EX_UNIMPL_U32) return -1;
    if (a != kLinkVec[i].act) return 0;
  }
  return 1;
}

/* Cham offline: trong L07_Init va khi l07_cmd = 99 */
static void ExRunOffline(void)
{
  ExSetFrom(&l07_ex[0], ExCheckHdr());
  ExSetFrom(&l07_ex[1], ExCheckOpt());
  ExSetFrom(&l07_ex[2], ExCheckTmr());
  ExSetFrom(&l07_ex[3], ExCheckNet());
  ExSetFrom(&l07_ex[4], ExCheckLink());
  l07_ex_dhcp_live = l07_ex_lease_live = l07_ex_net_live = l07_ex_link_live = 0;
  ExUpdateDone();
}

static void ExFail(uint32_t i)
{
  l07_ex[i] = EX_FAIL;
  ExUpdateDone();
}

/* code 7.1 + code 7.2 online: xem moi frame nhan, lay goi DHCP server -> client (UDP 67 -> 68) gui cho MAC cua board */
static void ExDhcpRx(const struct pbuf *p)
{
  if ((l07_ex[0] != EX_PASS) && (l07_ex[1] != EX_PASS)) return;
  const uint8_t *f = (const uint8_t *)p->payload;
  if (p->len < (SIZEOF_ETH_HDR + IP_HLEN + 8U + 240U)) return;
  const struct eth_hdr *eh = (const struct eth_hdr *)f;
  if (eh->type != PP_HTONS(ETHTYPE_IP)) return;
  const struct ip_hdr *ih = (const struct ip_hdr *)(f + SIZEOF_ETH_HDR);
  if ((IPH_V(ih) != 4U) || (IPH_PROTO(ih) != IP_PROTO_UDP)) return;
  uint32_t ihl = IPH_HL_BYTES(ih);
  uint32_t off = SIZEOF_ETH_HDR + ihl;
  if ((ihl < IP_HLEN) || (p->len < off + 8U + 240U)) return;
  const uint8_t *u = f + off;
  if ((((uint32_t)u[0] << 8 | u[1]) != 67U) || (((uint32_t)u[2] << 8 | u[3]) != 68U)) return;
  uint32_t dlen = (((uint32_t)u[4] << 8) | u[5]);
  if (dlen < 8U) return;
  dlen -= 8U;
  if (dlen > p->len - off - 8U) dlen = p->len - off - 8U;
  const uint8_t *m = u + 8;
  if ((dlen < 240U) || (memcmp(m + 28, gnetif.hwaddr, 6) != 0)) return;   /* chaddr phai la MAC cua board */

  l07_rx_dhcp_cnt++;
  if (l07_ex[0] == EX_PASS)
  {
    if (Ex_DhcpCheckHeader(m, dlen) != 0) { ExFail(0); return; }       /* goi that cua server luon hop le */
  }
  if (l07_ex[1] != EX_PASS) return;

  const uint8_t *opt = m + 240;
  uint32_t olen = dlen - 240U;
  const uint8_t *v = NULL;
  int32_t r = Ex_DhcpFindOption(opt, olen, 53, &v);
  if ((r != 1) || (v == NULL)) { ExFail(1); return; }                   /* option 53 bat buoc, dai 1 byte */
  l07_rx_type = v[0];
  if (l07_ex[0] == EX_PASS) l07_rx_type_name = Ex_DhcpTypeName(v[0]);

  s_ackHasLease = s_ackHasServer = s_ackHasMask = 0;
  r = Ex_DhcpFindOption(opt, olen, 51, &v);
  if (r == 4) { s_ackHasLease = 1; s_ackLease = Be32(v); l07_rx_lease_s = s_ackLease; }
  r = Ex_DhcpFindOption(opt, olen, 54, &v);
  if (r == 4)
  {
    s_ackHasServer = 1;
    memcpy(&s_ackServer, v, 4);          /* giu network order de so voi ip4_addr_t */
    for (uint32_t i = 0; i < 4U; i++) l07_rx_server[i] = v[i];
  }
  r = Ex_DhcpFindOption(opt, olen, 1, &v);
  if (r == 4) { s_ackHasMask = 1; memcpy(&s_ackMask, v, 4); }
  s_ackValid = (l07_rx_type == 5U) ? 1U : 0U;                            /* chi doi chieu ACK */
}

static err_t L07_Input(struct pbuf *p, struct netif *inp)
{
  ExDhcpRx(p);
  return (s_prevInput != NULL) ? s_prevInput(p, inp) : ERR_VAL;
}

/* code 7.2 online: goi khi vua vao BOUND, so option cua ACK vua doc voi gia tri lwIP da luu */
static void ExDhcpOnBound(void)
{
  struct dhcp *d = Dhcp();
  if (!s_ackValid || (d == NULL) || (l07_ex[1] != EX_PASS)) return;
  s_ackValid = 0;
  int ok = 1;
  if (s_ackHasLease && (s_ackLease != d->offered_t0_lease)) ok = 0;
  if (s_ackHasServer && (s_ackServer != ip4_addr_get_u32(ip_2_ip4(&d->server_ip_addr)))) ok = 0;
  if (s_ackHasMask && (s_ackMask != ip4_addr_get_u32(netif_ip4_netmask(&gnetif)))) ok = 0;
  if (ok) l07_ex_dhcp_live++;
  else ExFail(1);
}

/* code 7.3 + code 7.4 online: goi moi 200 ms, sau khi module da cap nhat l07_*_left_s */
static void ExPeriodicLive(void)
{
  struct dhcp *d = Dhcp();
  if ((l07_ex[2] == EX_PASS) && (d != NULL) && dhcp_supplied_address(&gnetif) &&
      (d->offered_t0_lease != 0xFFFFFFFFUL))
  {
    L07_Timers_t o;
    uint32_t ph = Ex_DhcpTimers(d->offered_t0_lease, d->offered_t1_renew, d->offered_t2_rebind, l07_since_ack_s, &o);
    int ok = (o.t1Left == l07_t1_left_s) && (o.t2Left == l07_t2_left_s) && (o.leaseLeft == l07_lease_left_s) &&
             (o.leaseMin == d->t0_timeout) && (o.t2Min == d->t2_timeout) &&
             ((d->t1_timeout == 0U) || (o.t1Min == d->t1_timeout));   /* lwIP xoa t1_timeout khi T1 >= T2 */
    if (ok) { l07_ex_phase = ph; l07_ex_lease_live++; }
    else ExFail(2);
  }

  const ip4_addr_t *ip = netif_ip4_addr(&gnetif);
  if ((l07_ex[3] == EX_PASS) && !ip4_addr_isany_val(*ip))
  {
    const ip4_addr_t *mk = netif_ip4_netmask(&gnetif);
    uint32_t net = 0, bc = 0;
    int32_t r = Ex_IpCheckOffer(lwip_ntohl(ip4_addr_get_u32(ip)), lwip_ntohl(ip4_addr_get_u32(mk)),
                                lwip_ntohl(ip4_addr_get_u32(netif_ip4_gw(&gnetif))), &net, &bc);
    ip4_addr_t refNet;
    ip4_addr_get_network(&refNet, ip, mk);
    if ((r == 0) && (lwip_htonl(net) == ip4_addr_get_u32(&refNet)) &&
        ip4_addr_isbroadcast_u32(lwip_htonl(bc), &gnetif))
    {
      l07_ex_net_live++;
      for (uint32_t i = 0; i < 4U; i++)
      {
        l07_net[i]   = (uint8_t)(net >> (24U - 8U * i));
        l07_bcast[i] = (uint8_t)(bc >> (24U - 8U * i));
      }
    }
    else
    {
      ExFail(3);
    }
  }
}

/* code 7.5 online: so trang thai sau dhcp_network_changed() voi hanh dong ham cua ban du doan */
static void ExLinkLive(uint32_t before, uint32_t after)
{
  if ((l07_ex[4] != EX_PASS) || (before > 12U)) return;
  uint32_t a = Ex_DhcpOnLink(before, 1U, 0U);
  uint32_t expect = (a == L07_ACT_REBOOT) ? DHCP_STATE_REBOOTING :
                    (a == L07_ACT_DISCOVER) ? DHCP_STATE_SELECTING : before;
  if (after == expect) l07_ex_link_live++;
  else ExFail(4);
}

/* code 7.6 online: theo doi FallbackTask() moi vong lap */
static void ExFallbackCheck(uint32_t st, uint32_t now)
{
  uint32_t mode = l07_mode;
  if ((mode == MODE_FALLBACK) && (s_fbPrevMode != MODE_FALLBACK))
  {
    ip4_addr_t want;
    L07_STATIC_IP(&want);
    if (l07_wait_bound_s < l07_fallback_after_s)        { l07_ex_fb_note = 3; l07_ex[5] = EX_FAIL; }
    else if (!ip4_addr_cmp(netif_ip4_addr(&gnetif), &want)) { l07_ex_fb_note = 2; l07_ex[5] = EX_FAIL; }
    else                                                { l07_ex_fb_note = 0; l07_ex[5] = EX_PASS; }
    ExUpdateDone();
  }
  if ((mode == MODE_DHCP) && l07_link_up && (st != DHCP_STATE_BOUND) && (l07_ex[5] != EX_PASS) &&
      (l07_wait_bound_s >= l07_fallback_after_s + 2U))
  {
    if (l07_ex[5] != EX_TODO) { l07_ex_fb_note = 1; l07_ex[5] = EX_TODO; ExUpdateDone(); }
  }
  if ((mode == MODE_FALLBACK) && (st == DHCP_STATE_BOUND))
  {
    if (s_fbBoundTick == 0U) s_fbBoundTick = now | 1U;
    else if ((now - s_fbBoundTick) > 2000U) { l07_ex_fb_note = 4; l07_ex[5] = EX_FAIL; ExUpdateDone(); }
  }
  else
  {
    s_fbBoundTick = 0;
  }
  s_fbPrevMode = mode;
}

/* Goi tu ben trong netif_set_link_up/down (xem ethernet_link_check_state trong ethernetif.c).
   Khi link len, lwIP da goi dhcp_network_changed() TRUOC callback nay. */
static void L07_LinkCallback(struct netif *netif)
{
  if (netif_is_link_up(netif))
  {
    l07_link_up_cnt++;
    s_stateBeforeLink = s_prevState;
    l07_state_at_linkup = DhcpState();
    s_linkUpEvent = 1;
  }
  else
  {
    l07_link_down_cnt++;
  }
  if (s_prevLinkCb) s_prevLinkCb(netif);   /* goi tiep ham cua lwip.c (ethernet_link_status_updated) */
}

static void StartWait(void)
{
  s_tWait = HAL_GetTick();
  if (s_tWait == 0U) s_tWait = 1U;
}

static void SetStatic(uint32_t mode)
{
  ip4_addr_t ip, mask, gw;
  L07_STATIC_IP(&ip); L07_STATIC_MASK(&mask); L07_STATIC_GW(&gw);
  netif_set_addr(&gnetif, &ip, &mask, &gw);
  l07_mode = mode;
}

static void HandleCommand(void)
{
  err_t e = ERR_OK;
  switch (l07_cmd)
  {
    case 1:
      dhcp_release_and_stop(&gnetif);
      s_tWait = 0;
      break;
    case 2:
      e = dhcp_start(&gnetif);       /* ERR_ARG neu netif dang down (rut cap) */
      if (e == ERR_OK) StartWait();
      break;
    case 3:
      if (dhcp_supplied_address(&gnetif)) e = dhcp_renew(&gnetif);
      else e = ERR_VAL;              /* chua co lease thi khong co gi de renew */
      break;
    case 4:
      dhcp_release_and_stop(&gnetif);  /* phai dung DHCP truoc, neu khong lan renew sau se ghi de IP tinh */
      SetStatic(MODE_STATIC);
      s_tWait = 0;
      break;
    case 5:
      netif_set_addr(&gnetif, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4);
      l07_mode = MODE_DHCP;
      e = dhcp_start(&gnetif);
      if (e == ERR_OK) StartWait();
      break;
    case 6:
    {
      uint32_t before = DhcpState();
      dhcp_network_changed(&gnetif);
      ExLinkLive(before, DhcpState());   /* bai tap code 7.5 */
      StartWait();
      break;
    }
    case 7:
      l07_link_up_cnt = l07_link_down_cnt = 0;
      l07_bound_cnt = l07_recover_cnt = 0;
      l07_bind_time_ms = 0;
      break;
    case 99:
      ExRunOffline();
      break;
    default:
      break;
  }
  l07_last_err = e;
  l07_cmd = 0;
}

/* ------------------------------------------------------------------
 * TODO bai tap 7.6 (bai code code 7.6): IP tinh du phong (fallback).
 * Neu dang o MODE_DHCP, link dang len, va l07_wait_bound_s >= l07_fallback_after_s
 * ma van chua BOUND, hay:
 *   - gan IP tinh bang SetStatic(MODE_FALLBACK)
 *   - QUYET DINH: co de DHCP tiep tuc DISCOVER o nen hay khong? (goi y o trang docs)
 * Neu dang o MODE_FALLBACK va DHCP vao BOUND (server da quay lai) thi dua l07_mode ve MODE_DHCP.
 * Loi giai mau: docs/lesson07-dhcp-link.html, bai 7.6.
 * ------------------------------------------------------------------ */
static void FallbackTask(void)
{
  /* TODO: viet code o day */
}

void L07_Init(void)
{
  /* Noi them link callback, giu lai callback cu cua lwip.c de goi tiep */
  s_prevLinkCb = gnetif.link_callback;
  netif_set_link_callback(&gnetif, L07_LinkCallback);
  l07_link_up = netif_is_link_up(&gnetif) ? 1U : 0U;
  StartWait();                       /* MX_LWIP_Init da goi dhcp_start() */
  s_tick = HAL_GetTick();

  /* Bai tap code 7.1/code 7.2: xem moi frame nhan truoc lwIP, roi chuyen tiep cho ham cu (ethernet_input) */
  if (gnetif.input != L07_Input)
  {
    s_prevInput = gnetif.input;
    gnetif.input = L07_Input;
  }
  memset((void *)l07_ex, 0, sizeof(l07_ex));
  s_fbPrevMode = l07_mode;
  ExRunOffline();
}

void L07_MainFunction(void)
{
  struct dhcp *d;
  uint32_t st, now;

  if (l07_cmd != 0U) HandleCommand();

  /* Link vua len: neu DHCP da OFF (vi du lease het han khi dang rut cap, hoac lenh 1),
     dhcp_network_changed() se "stay off" -> khong ai cap IP nua. Cuu bang dhcp_start(). */
  if (s_linkUpEvent)
  {
    s_linkUpEvent = 0;
    if (l07_mode != MODE_STATIC) StartWait();
    ExLinkLive(s_stateBeforeLink, l07_state_at_linkup);   /* bai tap code 7.5 */
    uint32_t act;
    if (l07_ex[4] == EX_PASS)
      act = Ex_DhcpOnLink(DhcpState(), 1U, l07_fix_off_on_linkup);   /* code 7.5 DAT: dung ham cua ban */
    else
      act = (l07_fix_off_on_linkup && (DhcpState() == DHCP_STATE_OFF)) ? L07_ACT_START : L07_ACT_NONE;
    if ((l07_mode != MODE_STATIC) && (act == L07_ACT_START))
    {
      if (dhcp_start(&gnetif) == ERR_OK) l07_recover_cnt++;
    }
  }

  /* Theo doi state moi vong lap de bat duoc ca trang thai ngan nhu CHECKING */
  st = DhcpState();
  now = HAL_GetTick();
  if (st != s_prevState)
  {
    l07_state_hist[l07_hist_idx] = (uint8_t)st;
    l07_hist_idx = (l07_hist_idx + 1U) % 16U;
    if (st == DHCP_STATE_BOUND)
    {
      l07_bound_cnt++;
      s_tBound = now;
      if (s_tWait != 0U) { l07_bind_time_ms = now - s_tWait; s_tWait = 0; }
      ExDhcpOnBound();                 /* bai tap code 7.2: doi chieu option ACK voi lwIP */
    }
    s_prevState = st;
  }
  l07_dhcp_state = st;

  FallbackTask();
  ExFallbackCheck(st, now);          /* bai tap code 7.6 */

  /* Moi 200 ms: cap nhat cac bien quan sat */
  if (now - s_tick < 200U) return;
  s_tick = now;

  l07_link_up = netif_is_link_up(&gnetif) ? 1U : 0U;
  CopyAddr(l07_ip,   netif_ip4_addr(&gnetif));
  CopyAddr(l07_mask, netif_ip4_netmask(&gnetif));
  CopyAddr(l07_gw,   netif_ip4_gw(&gnetif));

  d = Dhcp();
  if (d != NULL)
  {
    l07_dhcp_tries = d->tries;
    l07_xid        = d->xid;
    CopyAddr(l07_server, ip_2_ip4(&d->server_ip_addr));
    l07_lease_s = d->offered_t0_lease;
    l07_t1_s    = d->offered_t1_renew;
    l07_t2_s    = d->offered_t2_rebind;
    l07_lwip_t1_min         = d->t1_renew_time;
    l07_lwip_t2_min         = d->t2_rebind_time;
    l07_lwip_lease_used_min = d->lease_used;
  }

  if (dhcp_supplied_address(&gnetif))
  {
    uint32_t since = (now - s_tBound) / 1000U;
    l07_since_ack_s  = since;
    l07_t1_left_s    = (l07_t1_s > since) ? l07_t1_s - since : 0U;
    l07_t2_left_s    = (l07_t2_s > since) ? l07_t2_s - since : 0U;
    l07_lease_left_s = (l07_lease_s > since) ? l07_lease_s - since : 0U;
  }
  else
  {
    l07_since_ack_s = l07_t1_left_s = l07_t2_left_s = l07_lease_left_s = 0;
  }

  l07_wait_bound_s = (s_tWait != 0U && l07_link_up) ? (now - s_tWait) / 1000U : 0U;

  ExPeriodicLive();                  /* bai tap code 7.3, code 7.4 */
}
