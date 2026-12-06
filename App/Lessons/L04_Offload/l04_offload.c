/*
 * l04_offload.c - Bai 04: offload checksum va bo loc dia chi MAC.
 * Ly thuyet: docs/lesson04-checksum-filter.html, muc 8 la bai tap code, muc 9 la bai tap tren mach.
 *
 * Module nay:
 *   - Moi 200 ms giai ma MACFFR, MACHTHR/MACHTLR, MACA0..3, MACCR.IPCO, DMAOMR.DTCEFD.
 *   - Moi 1 s doc bo dem MMC va tinh toc do (frame/giay).
 *   - Chen mot ham vao gnetif.input de dem frame da QUA bo loc MAC (unicast/broadcast/multicast)
 *     va tu kiem checksum IPv4/UDP bang phan mem (de thay goi hong co lot vao lwIP khong).
 *   - Mo UDP port 40004: nhan goi nao thi tra loi "L04 ..." cho ben gui (dung voi tools/lesson04_filter_test.py).
 *   - Sau khi co IP: bat IGMP trong lwIP va join nhom 239.1.2.3 (chi o phan mem, KHONG mo bo loc MAC).
 *
 * Bien xem trong Live Expressions:
 *   l04_macffr, l04_ffr.*       : thanh ghi loc frame (tho + tung bit PM, HU, HM, DAIF, PAM, BFD, PCF, SAIF, SAF, HPF, RA)
 *   l04_hthr, l04_htlr          : bang hash 64 bit (MACHTHR = bit 63..32, MACHTLR = bit 31..0)
 *   l04_maca[0..3].*            : 4 dia chi perfect filter (mac[6], ae, sa, mbc)
 *   l04_ipco, l04_dtcefd        : 1 = MAC kiem checksum Rx | 1 = KHONG bo frame loi checksum (chuyen len CPU)
 *   l04_mmc.*                   : bo dem MMC (rx_unicast, rx_crc_err, rx_align_err, tx_good, tx_1col, tx_mcol, mmccr)
 *   l04_rx_uc_ps, l04_tx_ps     : toc do tu MMC (frame/giay)
 *   l04_sw.*                    : frame da qua bo loc, dem trong gnetif.input (uc_mine, uc_other, bcast, mcast, ...)
 *   l04_sw_bc_ps, l04_sw_mc_ps, l04_sw_uc_ps, l04_sw_ucother_ps : toc do tuong ung
 *   l04_last_dst[6], l04_last_type : MAC dich va EtherType cua frame vua qua bo loc
 *   l04_udp_rx, l04_udp_rx_mc, l04_udp_rx_bc : so goi UDP toi port 40004 ma lwIP giao cho ung dung
 *   l04_udp_bad_sw              : so goi UDP 40004 sai checksum (kiem bang phan mem) ma VAN lot vao lwIP
 *   l04_ip_bad_sw               : so goi IPv4 sai checksum header ma van lot vao lwIP
 *   l04_csum_rdes0, l04_csum_rdes4 : trang thai descriptor cua goi UDP 40004 gan nhat (xem docs, muc 3)
 *   l04_last_iphdr[20]          : IPv4 header cua goi ICMP (ping) gan nhat toi board, xem dang Hex
 *   l04_hash_index, l04_hash_selftest : ket qua TODO bai 4.5 (0xFF = chua lam)
 *   l04_igmp_joined             : 1 = lwIP da join 239.1.2.3
 *   l04_status                  : ket qua lenh gan nhat (0 OK, 1 tham so sai, 2 chua lam TODO)
 *
 * Bai tap code (docs muc 8), ket qua cham:
 *   l04_ex[6]                   : 0 chua chay, 1 DAT, 2 SAI, 3 con TODO  (o i = bai code 4.(i+1))
 *   l04_ex_done                 : so bai DAT
 *   l04_ex_bad[6]               : so thu tu vector sai dau tien (1, 2, ...), 100 = sai khi kiem tren du lieu that
 *   l04_ex_online[6]            : so lan ham cua ban da duoc kiem DUNG tren du lieu that
 * Ket qua dung ham cua ban (chi khi bai tuong ung DAT):
 *   l04_ex_ip_ok, l04_ex_ip_bad : so IPv4 header that ma InetChecksum() cua ban thay dung / sai (4.1)
 *   l04_ffr_rebuilt             : BuildFfr(l04_ffr), phai bang l04_macffr (4.2)
 *   l04_slot_mac[6], l04_slot_reg, l04_slot_mask : ket qua McastHashSlot(l04_arg_ip) cua lenh 15 (4.4)
 *   l04_ex_udp_ok               : so goi UDP that ma UdpChecksum() cua ban tinh lai dung (4.5)
 *   l04_pred_pass, l04_model_miss : frame that duoc FilterPredict() du doan PASS | frame toi ma mo hinh noi DROP (4.6)
 *
 * l04_cmd (ghi so, tu ve 0 khi xong). Tham so: l04_arg_mac[6], l04_arg_slot (1..3), l04_arg_ip[4]
 *   1  = dao PM   (promiscuous: nhan moi frame)
 *   2  = dao PAM  (pass all multicast)
 *   3  = dao BFD  (CANH BAO: chan broadcast -> ARP/DHCP hong, ping se mat sau khi PC xoa ARP cache)
 *   4  = dao RA   (receive all)
 *   5  = them l04_arg_mac vao perfect filter MACA[l04_arg_slot] (loc theo dich, AE = 1)
 *   6  = xoa perfect filter MACA[l04_arg_slot] (AE = 0)
 *   7  = them l04_arg_mac vao bang hash (can lam TODO), bat HM (multicast) hoac HU (unicast) + HPF
 *   8  = xoa bang hash, tat HM/HU/HPF
 *   9  = dao IPCO (CANH BAO: tat thi goi hong checksum lot thang vao lwIP vi CHECKSUM_CHECK_* = 0)
 *   10 = dao DTCEFD (1 = MAC khong bo frame loi checksum ma chuyen len CPU)
 *   11 = xoa bo dem MMC (MMCCR.CR) va bo dem phan mem
 *   12 = dao dong bang MMC (MMCCR.MCF)
 *   13 = dat san MMC gan tran (MCP + MCFHP: 0xFFFF_FFF0) de xem bo dem quay vong
 *   14 = tra ve mac dinh: MACFFR = 0, tat MACA1..3, xoa hash, IPCO = 1, DTCEFD = 0
 *   15 = mo bo loc hash cho nhom IPv4 l04_arg_ip (mac dinh 239.1.2.3) bang McastHashSlot() cua ban
 *        (can bai code 4.4 DAT), bat HM + HPF, va join nhom do trong lwIP. Xoa bang lenh 8.
 *   99 = cham lai bai tap code (chay lai vector offline, xoa ket qua online)
 */
#include "l04_offload.h"
#include "app_main.h"
#include "main.h"
#include "exercise.h"
#include "lwip/netif.h"
#include "lwip/udp.h"
#include "lwip/igmp.h"
#include "lwip/ip.h"
#include "lwip/ip_addr.h"
#include "lwip/pbuf.h"
#include <stdio.h>
#include <string.h>

#define L04_UDP_PORT     40004U

typedef struct
{
  uint8_t pm, hu, hm, daif, pam, bfd, pcf, saif, saf, hpf, ra;
} L04_Ffr_t;

/* Anh chup cau hinh bo loc dich (bai code 4.6) */
typedef struct
{
  uint32_t macffr;      /* thanh ghi MACFFR */
  uint32_t hthr, htlr;  /* bang hash: MACHTHR = bit 63..32, MACHTLR = bit 31..0 */
  uint8_t  mac[4][6];   /* MACA0..3, mac[k][0] la byte di tren day dau tien */
  uint8_t  ae[4];       /* khe k dang bat (ae[0] luon = 1) */
  uint8_t  sa[4];       /* 1 = khe k so voi MAC NGUON, khong dung de loc dich */
} L04_FilterCfg_t;

#define L04_NEX          6U      /* so bai tap code */

typedef struct
{
  uint8_t  mac[6];   /* mac[0] la byte di tren day dau tien */
  uint8_t  ae;       /* address enable (MACA0 luon bat) */
  uint8_t  sa;       /* 1 = so voi dia chi NGUON, 0 = so voi dia chi dich */
  uint8_t  mbc;      /* mask byte control [29:24]: bit k = 1 thi bo qua byte k khi so sanh */
} L04_MacAddr_t;

typedef struct
{
  uint32_t rx_unicast;   /* MMCRGUFCR: frame unicast tot da nhan */
  uint32_t rx_crc_err;   /* MMCRFCECR: frame loi CRC */
  uint32_t rx_align_err; /* MMCRFAECR: frame loi alignment (so bit le) */
  uint32_t tx_good;      /* MMCTGFCR: frame gui tot */
  uint32_t tx_1col;      /* MMCTGFSCCR: gui tot sau dung 1 collision (half-duplex) */
  uint32_t tx_mcol;      /* MMCTGFMSCCR: gui tot sau >1 collision (half-duplex) */
  uint32_t mmccr;        /* thanh ghi dieu khien MMC */
} L04_Mmc_t;

typedef struct
{
  uint32_t total;     /* tong frame qua bo loc, toi duoc gnetif.input */
  uint32_t uc_mine;   /* unicast toi dung MAC cua board */
  uint32_t uc_other;  /* unicast toi MAC KHAC (chi thay khi PM / RA / perfect filter them) */
  uint32_t bcast;     /* FF:FF:FF:FF:FF:FF */
  uint32_t mcast;     /* bit 0 cua byte dau = 1, tru broadcast */
  uint32_t ipv4;
  uint32_t arp;
  uint32_t other_type;
} L04_Sw_t;

extern ETH_HandleTypeDef heth;
extern struct netif gnetif;
extern ETH_DMADescTypeDef DMARxDscrTab[ETH_RX_DESC_CNT];

volatile uint32_t      l04_macffr = 0;
volatile L04_Ffr_t     l04_ffr;
volatile uint32_t      l04_hthr = 0, l04_htlr = 0;
volatile L04_MacAddr_t l04_maca[4];
volatile uint32_t      l04_ipco = 0, l04_dtcefd = 0;
volatile L04_Mmc_t     l04_mmc;
volatile uint32_t      l04_rx_uc_ps = 0, l04_tx_ps = 0;
volatile L04_Sw_t      l04_sw;
volatile uint32_t      l04_sw_bc_ps = 0, l04_sw_mc_ps = 0, l04_sw_uc_ps = 0, l04_sw_ucother_ps = 0;
volatile uint8_t       l04_last_dst[6];
volatile uint32_t      l04_last_type = 0;
volatile uint32_t      l04_udp_rx = 0, l04_udp_rx_mc = 0, l04_udp_rx_bc = 0;
volatile uint32_t      l04_udp_bad_sw = 0, l04_ip_bad_sw = 0;
volatile uint32_t      l04_csum_rdes0 = 0, l04_csum_rdes4 = 0;
volatile uint8_t       l04_last_iphdr[20];
volatile uint32_t      l04_hash_index = 0xFFU, l04_hash_selftest = 0xFFU;
volatile uint32_t      l04_igmp_joined = 0;
volatile uint32_t      l04_status = 0;
volatile uint8_t       l04_arg_mac[6] = { 0x01, 0x00, 0x5E, 0x01, 0x02, 0x03 };  /* MAC cua nhom 239.1.2.3 */
volatile uint32_t      l04_arg_slot = 1;
volatile uint8_t       l04_arg_ip[4] = { 239, 1, 2, 3 };   /* nhom IPv4 cho lenh 15 */
volatile uint32_t      l04_cmd = 0;

/* Bai tap code */
volatile uint8_t       l04_ex[EX_MAX];
volatile uint8_t       l04_ex_done = 0;
volatile uint8_t       l04_ex_bad[EX_MAX];
volatile uint32_t      l04_ex_online[EX_MAX];
volatile uint32_t      l04_ex_ip_ok = 0, l04_ex_ip_bad = 0;
volatile uint32_t      l04_ffr_rebuilt = 0xFFFFFFFFUL;
volatile uint8_t       l04_slot_mac[6];
volatile uint32_t      l04_slot_reg = 0xFFU, l04_slot_mask = 0;
volatile uint32_t      l04_ex_udp_ok = 0;
volatile uint32_t      l04_pred_pass = 0, l04_model_miss = 0;

static netif_input_fn s_prevInput = NULL;
static L04_FilterCfg_t s_fcfg;            /* anh chup cau hinh bo loc, cap nhat trong DecodeRegs() */
static uint32_t s_cfgTick = 0;            /* lan cuoi doi cau hinh bang l04_cmd */
static struct udp_pcb *s_pcb = NULL;
static uint32_t s_tickDecode = 0, s_tickRate = 0;
static uint32_t s_lastRxUc = 0, s_lastTx = 0;
static uint32_t s_lastBc = 0, s_lastMc = 0, s_lastUc = 0, s_lastUcOther = 0;

/* ========================= Tien ich ========================= */

/* Thanh ghi MAC nam o mien clock RX_CLK/TX_CLK: ghi, doi >= 4 chu ky clock do, ghi lai (giong HAL) */
static void MacRegWrite(__IO uint32_t *reg, uint32_t val)
{
  *reg = val;
  uint32_t tmp = *reg;
  for (volatile uint32_t i = 0; i < 300U; i++) { }
  *reg = tmp;
}

/* CRC-32 chuan Ethernet (giong FCS): da thuc dao 0xEDB88320, khoi tao 0xFFFFFFFF, dao bit cuoi */
static uint32_t EthCrc32(const uint8_t *data, uint32_t len)
{
  uint32_t crc = 0xFFFFFFFFU;
  for (uint32_t i = 0; i < len; i++)
  {
    crc ^= data[i];
    for (uint32_t b = 0; b < 8U; b++)
    {
      crc = (crc & 1U) ? ((crc >> 1) ^ 0xEDB88320U) : (crc >> 1);
    }
  }
  return ~crc;
}

/* ======================================================================
 * ===================== BAI TAP CODE ===================== (docs muc 8)
 * Moi ham duoi day con TODO. Viet xong, build, nap, roi xem l04_ex[] trong
 * Live Expressions (1 = DAT, 2 = SAI, 3 = con TODO). Ghi l04_cmd = 99 de cham lai.
 * Con TODO thi de nguyen dong "return ..." co san de bo cham biet ban chua lam.
 * ====================================================================== */

/* ---- Bai code 4.1 (co ban): checksum Internet (RFC 1071) ----
 * Cong cac word 16 bit big-endian cua data[0..len-1] (byte le: coi nhu co them 0x00 o cuoi),
 * gap carry vong lai 16 bit thap cho toi khi het carry, roi dao bit. Tra ve 0..0xFFFF.
 * Kiem tra: IPv4 header co truong checksum = 0 -> ra dung checksum can dien;
 * header da co checksum dung -> ra 0. {0x01,0x02,0x03} -> 0xFBFD. len = 0 -> 0xFFFF.
 * Tren board: moi IPv4 header that toi board deu duoc kiem bang ham nay. */
static uint32_t InetChecksum(const uint8_t *data, uint32_t len)
{
  /* TODO */
  (void)data; (void)len;
  return EX_UNIMPL_U32;
}

/* ---- Bai code 4.2 (co ban): dung lai gia tri MACFFR tu cac co ----
 * Nguoc voi DecodeRegs(): tu struct co (moi truong 0/1, rieng pcf la 0..3) ghep thanh gia tri
 * 32 bit cua thanh ghi MACFFR. Goi y: ETH_MACFFR_PM, _HU, _HM, _DAIF, _PAM, _BFD, _SAIF, _SAF,
 * _HPF, _RA; PCF la truong 2 bit bat dau o ETH_MACFFR_PCF_Pos.
 * Kiem tra: pam = hpf = 1 -> 0x00000410 ; pcf = 3, ra = 1 -> 0x800000C0.
 * Tren board: BuildFfr(l04_ffr) phai bang dung ETH->MACFFR, ke ca sau khi ban dao bit bang l04_cmd. */
static uint32_t BuildFfr(const L04_Ffr_t *f)
{
  /* TODO */
  (void)f;
  return EX_UNIMPL_U32;
}

/* ---- Bai code 4.3 (trung binh) - TODO cu cua bai 4.5 tren mach ----
 * Tra ve chi so 0..63 trong bang hash 64 bit cho dia chi MAC dich 'mac'.
 * Goi y (xem docs muc 5): lay crc = EthCrc32(mac, 6), DAO NGUOC thu tu 32 bit
 * (CMSIS co san __RBIT), roi lay 6 bit cao nhat.
 * Kiem tra: 1F:52:41:9C:B6:AF -> 0x2C ; A0:0A:98:00:00:45 -> 0x07 (vi du trong RM0090).
 * Chua lam thi de nguyen return 0xFF.
 */
static uint32_t HashIndex(const uint8_t mac[6])
{
  /* TODO */
  (void)mac;
  (void)EthCrc32;
  return 0xFFU;
}

/* ---- Bai code 4.4 (trung binh): nhom IPv4 multicast -> MAC -> o trong bang hash ----
 * Neu ip[0] khong nam trong 224..239: tra 2 (khong phai multicast), khong can dien gi.
 * Nguoc lai: mac = 01:00:5E + 23 bit thap cua IP (bit cao cua ip[1] bi bo);
 * h = HashIndex(mac) (bai 4.3); *mask = 1 << (h & 31);
 * tra 1 neu bit nam o MACHTHR (h >= 32), 0 neu o MACHTLR.
 * Kiem tra: 239.1.2.3 -> 01:00:5E:01:02:03, tra 0, mask 0x40 ; 224.0.0.251 -> tra 1, mask 0x10000.
 * Can lam bai 4.3 truoc. Tren board: lenh 15 dung ham nay de mo bo loc that. */
static uint32_t McastHashSlot(const uint8_t ip[4], uint8_t mac[6], uint32_t *mask)
{
  /* TODO */
  (void)ip; (void)mac; (void)mask;
  return EX_UNIMPL_U32;
}

/* ---- Bai code 4.5 (trung binh): checksum UDP voi pseudo-header ----
 * src, dst: IP nguon / dich (4 byte, thu tu tren day). udp: UDP header + du lieu, udpLen byte.
 * Cong theo dung kieu bai 4.1: pseudo-header (src, dst, 0x00, 17, udpLen) + udp[0..udpLen-1]
 * (lay nguyen cac byte, nguoi goi tu dat truong checksum udp[6..7] = 0 truoc khi tinh).
 * Tra ve ~tong; neu ket qua bang 0x0000 thi tra 0xFFFF (RFC 768: 0 nghia la "khong tinh").
 * Kiem tra: xem vector trong Check45(). Tren board: tinh lai checksum cua goi UDP that toi board. */
static uint32_t UdpChecksum(const uint8_t src[4], const uint8_t dst[4], const uint8_t *udp, uint32_t udpLen)
{
  /* TODO */
  (void)src; (void)dst; (void)udp; (void)udpLen;
  return EX_UNIMPL_U32;
}

/* ---- Bai code 4.6 (nang cao): du doan MAC co cho frame qua bo loc dich khong ----
 * Tra 1 = PASS, 0 = DROP, 2 = cau hinh co DAIF hoac SAF (mo hinh nay khong xet).
 * Mo hinh rut gon theo docs muc 4 (khong xet PCF/control frame, MBC coi nhu 0):
 *   1. DAIF hoac SAF = 1 -> 2.          2. PM hoac RA = 1 -> PASS.
 *   3. Broadcast FF:FF:FF:FF:FF:FF     -> PASS neu BFD = 0, DROP neu BFD = 1.
 *   4. Multicast (bit 0 cua da[0] = 1): PAM -> PASS; HM -> PASS neu khop hash, hoac (HPF va khop perfect);
 *      khong HM -> PASS neu khop perfect.  Perfect cho multicast: khe 1..3 co ae = 1 va sa = 0.
 *   5. Unicast: HU -> PASS neu khop hash, hoac (HPF va khop perfect); khong HU -> khop perfect.
 *      Perfect cho unicast: khe 0 (luon bat) va khe 1..3 co ae = 1, sa = 0.
 * "Khop hash": h = HashIndex(da), bit (h & 31) cua (h >= 32 ? hthr : htlr) = 1.
 * Tren board: moi frame thuc su toi gnetif.input deu duoc dua vao ham nay. */
static uint32_t FilterPredict(const L04_FilterCfg_t *cfg, const uint8_t da[6])
{
  /* TODO */
  (void)cfg; (void)da;
  return EX_UNIMPL_U32;
}

/* ===================== HET PHAN BAI TAP CODE ===================== */

/* Cong don cac word 16 bit (big-endian) vao acc, chua gap carry */
static uint32_t SumBytes(const uint8_t *d, uint32_t n, uint32_t acc)
{
  while (n > 1U)
  {
    acc += ((uint32_t)d[0] << 8) | d[1];
    d += 2;
    n -= 2U;
  }
  if (n) acc += (uint32_t)d[0] << 8;   /* byte le: dem them 0 o cuoi */
  return acc;
}

static uint16_t Fold(uint32_t acc)
{
  while (acc >> 16) acc = (acc & 0xFFFFU) + (acc >> 16);
  return (uint16_t)acc;
}

/* ===================== Code tham chieu (dung cho kiem tra online) ===================== */

static uint32_t Ref_Inet(const uint8_t *d, uint32_t n)
{
  return (uint16_t)~Fold(SumBytes(d, n, 0));
}

static uint32_t Ref_Udp(const uint8_t src[4], const uint8_t dst[4], const uint8_t *udp, uint32_t len)
{
  uint32_t acc = SumBytes(src, 4U, 0);
  acc = SumBytes(dst, 4U, acc);
  acc += 17U + len;
  acc = SumBytes(udp, len, acc);
  uint32_t c = (uint16_t)~Fold(acc);
  return (c == 0U) ? 0xFFFFU : c;
}

static uint32_t Ref_Hash(const uint8_t mac[6])
{
  return __RBIT(EthCrc32(mac, 6U)) >> 26;
}

static uint32_t Ref_Slot(const uint8_t ip[4], uint8_t mac[6], uint32_t *mask)
{
  if (ip[0] < 224U || ip[0] > 239U) return 2U;
  mac[0] = 0x01U; mac[1] = 0x00U; mac[2] = 0x5EU;
  mac[3] = ip[1] & 0x7FU; mac[4] = ip[2]; mac[5] = ip[3];
  uint32_t h = Ref_Hash(mac);
  *mask = 1UL << (h & 31U);
  return (h >= 32U) ? 1U : 0U;
}

static int Ref_Perfect(const L04_FilterCfg_t *c, const uint8_t da[6], uint32_t first)
{
  for (uint32_t k = first; k < 4U; k++)
  {
    if (k != 0U && (!c->ae[k] || c->sa[k])) continue;
    if (memcmp(c->mac[k], da, 6) == 0) return 1;
  }
  return 0;
}

static uint32_t Ref_Predict(const L04_FilterCfg_t *c, const uint8_t da[6])
{
  static const uint8_t bc[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
  uint32_t f = c->macffr;
  if (f & (ETH_MACFFR_DAIF | ETH_MACFFR_SAF)) return 2U;
  if (f & (ETH_MACFFR_PM | ETH_MACFFR_RA)) return 1U;
  if (memcmp(da, bc, 6) == 0) return (f & ETH_MACFFR_BFD) ? 0U : 1U;
  uint32_t h = Ref_Hash(da);
  int hashHit = (int)((((h >= 32U) ? c->hthr : c->htlr) >> (h & 31U)) & 1U);
  if (da[0] & 1U)
  {
    if (f & ETH_MACFFR_PAM) return 1U;
    if (f & ETH_MACFFR_HM) return (hashHit || ((f & ETH_MACFFR_HPF) && Ref_Perfect(c, da, 1U))) ? 1U : 0U;
    return Ref_Perfect(c, da, 1U) ? 1U : 0U;
  }
  if (f & ETH_MACFFR_HU) return (hashHit || ((f & ETH_MACFFR_HPF) && Ref_Perfect(c, da, 0U))) ? 1U : 0U;
  return Ref_Perfect(c, da, 0U) ? 1U : 0U;
}

/* ===================== Bo cham ===================== */

static void Grade(uint32_t i, int unimpl, uint32_t badVec)
{
  Ex_Set(&l04_ex[i], unimpl, badVec == 0U);
  l04_ex_bad[i] = unimpl ? 0U : (uint8_t)badVec;
  l04_ex_done = Ex_CountPass(l04_ex, L04_NEX);
}

/* Kiem tra online: chi xet bai da DAT offline; sai thi ha xuong SAI voi l04_ex_bad = 100 */
static void OnlineResult(uint32_t i, int ok)
{
  if (l04_ex[i] != EX_PASS) return;
  if (ok) { l04_ex_online[i]++; return; }
  l04_ex[i] = EX_FAIL;
  l04_ex_bad[i] = 100U;
  l04_ex_done = Ex_CountPass(l04_ex, L04_NEX);
}

static void Check41(void)
{
  /* IPv4 header (vi du kinh dien), checksum = 0 */
  static const uint8_t v1[20] = { 0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40, 0x00, 0x40, 0x11, 0x00, 0x00,
                                  0xC0, 0xA8, 0x00, 0x01, 0xC0, 0xA8, 0x00, 0xC7 };
  /* cung header, da dien checksum 0xB861 */
  static const uint8_t v2[20] = { 0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40, 0x00, 0x40, 0x11, 0xB8, 0x61,
                                  0xC0, 0xA8, 0x00, 0x01, 0xC0, 0xA8, 0x00, 0xC7 };
  static const uint8_t v3[3] = { 0x01, 0x02, 0x03 };                    /* so byte le */
  static const uint8_t v5[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x01 };  /* carry phai gap 2 lan */
  static const uint8_t v6[20] = { 0x45, 0x00, 0x00, 0x3C, 0x1C, 0x46, 0x40, 0x00, 0x40, 0x06, 0xB1, 0xE6,
                                  0xAC, 0x10, 0x0A, 0x63, 0xAC, 0x10, 0x0A, 0x0C };  /* TCP SYN, checksum dung */
  static const uint8_t v7[1] = { 0xAB };
  static const struct { const uint8_t *d; uint32_t n; uint32_t ans; } V[] = {
    { v1, 20U, 0xB861U }, { v2, 20U, 0x0000U }, { v3, 3U, 0xFBFDU }, { v3, 0U, 0xFFFFU },
    { v5, 6U, 0xFFFEU }, { v6, 20U, 0x0000U }, { v7, 1U, 0x54FFU },
  };
  uint32_t bad = 0;
  for (uint32_t k = 0; k < sizeof(V) / sizeof(V[0]); k++)
  {
    uint32_t r = InetChecksum(V[k].d, V[k].n);
    if (r == EX_UNIMPL_U32) { Grade(0, 1, 0); return; }
    if (bad == 0U && r != V[k].ans) bad = k + 1U;
  }
  Grade(0, 0, bad);
}

static void Check42(void)
{
  static const struct { L04_Ffr_t f; uint32_t ans; } V[] = {
    /* pm hu hm daif pam bfd pcf saif saf hpf ra */
    { { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00000000UL },
    { { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00000001UL },
    { { 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 }, 0x00000410UL },
    { { 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0 }, 0x00000080UL },
    { { 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 1 }, 0x800000C0UL },
    { { 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0 }, 0x00000404UL },
    { { 0, 0, 0, 0, 0, 1, 0, 1, 1, 0, 0 }, 0x00000320UL },
    { { 1, 1, 1, 1, 1, 1, 3, 1, 1, 1, 1 }, 0x800007FFUL },
  };
  uint32_t bad = 0;
  for (uint32_t k = 0; k < sizeof(V) / sizeof(V[0]); k++)
  {
    uint32_t r = BuildFfr(&V[k].f);
    if (r == EX_UNIMPL_U32) { Grade(1, 1, 0); return; }
    if (bad == 0U && r != V[k].ans) bad = k + 1U;
  }
  Grade(1, 0, bad);
}

static void Check43(void)
{
  static const struct { uint8_t mac[6]; uint8_t ans; } V[] = {
    { { 0x1F, 0x52, 0x41, 0x9C, 0xB6, 0xAF }, 0x2CU },   /* vi du 1 trong RM0090 */
    { { 0xA0, 0x0A, 0x98, 0x00, 0x00, 0x45 }, 0x07U },   /* vi du 2 trong RM0090 */
    { { 0x01, 0x00, 0x5E, 0x00, 0x00, 0xFB }, 48U },     /* mDNS 224.0.0.251 */
    { { 0x01, 0x00, 0x5E, 0x00, 0x00, 0x01 }, 32U },     /* 224.0.0.1 */
    { { 0x33, 0x33, 0x00, 0x00, 0x00, 0x01 }, 1U },      /* IPv6 all-nodes */
    { { 0x01, 0x00, 0x5E, 0x01, 0x02, 0x03 }, 6U },      /* 239.1.2.3 */
    { { 0x00, 0x80, 0xE1, 0x00, 0x00, 0x00 }, 13U },     /* MAC cua board */
  };
  uint32_t bad = 0;
  for (uint32_t k = 0; k < sizeof(V) / sizeof(V[0]); k++)
  {
    uint32_t r = HashIndex(V[k].mac);
    if (r == 0xFFU) { Grade(2, 1, 0); return; }
    if (bad == 0U && r != V[k].ans) bad = k + 1U;
  }
  Grade(2, 0, bad);
}

static void Check44(void)
{
  static const struct { uint8_t ip[4]; uint32_t ret; uint8_t mac[6]; uint32_t mask; } V[] = {
    { { 239, 1, 2, 3 },       0U, { 0x01, 0x00, 0x5E, 0x01, 0x02, 0x03 }, 0x00000040UL },
    { { 224, 0, 0, 251 },     1U, { 0x01, 0x00, 0x5E, 0x00, 0x00, 0xFB }, 0x00010000UL },
    { { 239, 129, 2, 3 },     0U, { 0x01, 0x00, 0x5E, 0x01, 0x02, 0x03 }, 0x00000040UL },  /* mat bit cao cua byte 2 */
    { { 224, 0, 0, 1 },       1U, { 0x01, 0x00, 0x5E, 0x00, 0x00, 0x01 }, 0x00000001UL },
    { { 239, 255, 255, 250 }, 0U, { 0x01, 0x00, 0x5E, 0x7F, 0xFF, 0xFA }, 0x00100000UL },  /* SSDP */
    { { 192, 168, 0, 110 },   2U, { 0 }, 0U },                                             /* unicast */
    { { 240, 0, 0, 1 },       2U, { 0 }, 0U },
  };
  uint32_t bad = 0;
  for (uint32_t k = 0; k < sizeof(V) / sizeof(V[0]); k++)
  {
    uint8_t mac[6] = { 0 };
    uint32_t mask = 0;
    uint32_t r = McastHashSlot(V[k].ip, mac, &mask);
    if (r == EX_UNIMPL_U32) { Grade(3, 1, 0); return; }
    int ok = (r == V[k].ret);
    if (ok && r != 2U) ok = (memcmp(mac, V[k].mac, 6) == 0) && (mask == V[k].mask);
    if (bad == 0U && !ok) bad = k + 1U;
  }
  Grade(3, 0, bad);
}

static void Check45(void)
{
  static const uint8_t pc[4] = { 192, 168, 0, 10 }, brd[4] = { 192, 168, 0, 110 };
  static const uint8_t any[4] = { 0, 0, 0, 0 }, all[4] = { 255, 255, 255, 255 };
  /* 50000 -> 40004, "hello" (do dai le) */
  static const uint8_t u1[13] = { 0xC3, 0x50, 0x9C, 0x44, 0x00, 0x0D, 0x00, 0x00, 0x68, 0x65, 0x6C, 0x6C, 0x6F };
  /* 50000 -> 40004, "L04!" */
  static const uint8_t u2[12] = { 0xC3, 0x50, 0x9C, 0x44, 0x00, 0x0C, 0x00, 0x00, 0x4C, 0x30, 0x34, 0x21 };
  /* du lieu chon de ~tong = 0x0000 -> phai tra 0xFFFF */
  static const uint8_t u3[10] = { 0x04, 0xD2, 0x9C, 0x44, 0x00, 0x0A, 0x00, 0x00, 0xDC, 0xFA };
  /* kieu DHCP Discover: 0.0.0.0:68 -> 255.255.255.255:67 */
  static const uint8_t u4[11] = { 0x00, 0x44, 0x00, 0x43, 0x00, 0x0B, 0x00, 0x00, 0x01, 0x02, 0x03 };
  static const struct { const uint8_t *s, *d, *u; uint32_t n, ans; } V[] = {
    { pc, brd, u1, 13U, 0xDAA3U }, { pc, brd, u2, 12U, 0x9E26U }, { pc, brd, u3, 10U, 0xFFFFU },
    { any, all, u4, 11U, 0xFB4FU },
  };
  uint32_t bad = 0;
  for (uint32_t k = 0; k < sizeof(V) / sizeof(V[0]); k++)
  {
    uint32_t r = UdpChecksum(V[k].s, V[k].d, V[k].u, V[k].n);
    if (r == EX_UNIMPL_U32) { Grade(4, 1, 0); return; }
    if (bad == 0U && r != V[k].ans) bad = k + 1U;
  }
  Grade(4, 0, bad);
}

static void Check46(void)
{
  static const uint8_t BOARD[6] = { 0x00, 0x80, 0xE1, 0x00, 0x00, 0x00 };
  static const uint8_t OTHER[6] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 };
  static const uint8_t BC[6]    = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
  static const uint8_t GRP[6]   = { 0x01, 0x00, 0x5E, 0x01, 0x02, 0x03 };   /* 239.1.2.3, hash 6 */
  static const uint8_t MDNS[6]  = { 0x01, 0x00, 0x5E, 0x00, 0x00, 0xFB };   /* hash 48 */
  static const uint8_t V6[6]    = { 0x33, 0x33, 0x00, 0x00, 0x00, 0x01 };   /* hash 1 */
  static const uint8_t *const DA[6] = { BOARD, OTHER, BC, GRP, MDNS, V6 };
  /* Moi dong: cau hinh (MACFFR, HTHR, HTLR, khe them: so khe, MAC, ae, sa) va ket qua cho 6 MAC dich tren */
  static const struct { uint32_t ffr, hthr, htlr; uint8_t slot; const uint8_t *smac; uint8_t ae, sa; uint8_t ans[6]; } V[] = {
    { 0x00000000UL, 0, 0,          0, NULL,  0, 0, { 1, 0, 1, 0, 0, 0 } },   /* mac dinh du an */
    { 0x00000001UL, 0, 0,          0, NULL,  0, 0, { 1, 1, 1, 1, 1, 1 } },   /* PM */
    { 0x00000020UL, 0, 0,          0, NULL,  0, 0, { 1, 0, 0, 0, 0, 0 } },   /* BFD */
    { 0x00000010UL, 0, 0,          0, NULL,  0, 0, { 1, 0, 1, 1, 1, 1 } },   /* PAM */
    { 0x00000000UL, 0, 0,          1, GRP,   1, 0, { 1, 0, 1, 1, 0, 0 } },   /* MACA1 = nhom */
    { 0x00000000UL, 0, 0,          1, GRP,   1, 1, { 1, 0, 1, 0, 0, 0 } },   /* MACA1 = nhom nhung SA = 1 */
    { 0x00000000UL, 0, 0,          2, GRP,   0, 0, { 1, 0, 1, 0, 0, 0 } },   /* MACA2 = nhom nhung AE = 0 */
    { 0x00000404UL, 0, 0x40,       0, NULL,  0, 0, { 1, 0, 1, 1, 0, 0 } },   /* HM + HPF, bit 6 */
    { 0x00000002UL, 0, 0x40,       0, NULL,  0, 0, { 0, 0, 1, 0, 0, 0 } },   /* HU khong HPF: mat unicast cua board */
    { 0x00000402UL, 0, 0x40,       0, NULL,  0, 0, { 1, 0, 1, 0, 0, 0 } },   /* HU + HPF */
    { 0x00000008UL, 0, 0,          0, NULL,  0, 0, { 2, 2, 2, 2, 2, 2 } },   /* DAIF: ngoai mo hinh */
    { 0x80000020UL, 0, 0,          0, NULL,  0, 0, { 1, 1, 1, 1, 1, 1 } },   /* RA (ke ca BFD) */
    { 0x00000004UL, 0, 0x40,       1, MDNS,  1, 0, { 1, 0, 1, 1, 0, 0 } },   /* HM khong HPF: MACA1 bi bo qua */
    { 0x00000000UL, 0, 0,          3, OTHER, 1, 0, { 1, 1, 1, 0, 0, 0 } },   /* MACA3 = unicast khac */
    { 0x00000004UL, 0x10000UL, 0,  0, NULL,  0, 0, { 1, 0, 1, 0, 1, 0 } },   /* HM, bit 48 (MACHTHR bit 16) */
  };
  static L04_FilterCfg_t c;
  uint32_t bad = 0;
  for (uint32_t k = 0; k < sizeof(V) / sizeof(V[0]); k++)
  {
    memset(&c, 0, sizeof(c));
    c.macffr = V[k].ffr; c.hthr = V[k].hthr; c.htlr = V[k].htlr;
    memcpy(c.mac[0], BOARD, 6); c.ae[0] = 1U;
    if (V[k].slot != 0U) { memcpy(c.mac[V[k].slot], V[k].smac, 6); c.ae[V[k].slot] = V[k].ae; c.sa[V[k].slot] = V[k].sa; }
    for (uint32_t j = 0; j < 6U; j++)
    {
      uint32_t r = FilterPredict(&c, DA[j]);
      if (r == EX_UNIMPL_U32) { Grade(5, 1, 0); return; }
      if (bad == 0U && r != V[k].ans[j]) bad = k + 1U;
    }
  }
  Grade(5, 0, bad);
}

static void RunOffline(void)
{
  for (uint32_t i = 0; i < EX_MAX; i++) { l04_ex[i] = EX_NOT_RUN; l04_ex_bad[i] = 0U; l04_ex_online[i] = 0U; }
  l04_ex_ip_ok = l04_ex_ip_bad = l04_ex_udp_ok = l04_pred_pass = l04_model_miss = 0U;
  Check41();
  Check42();
  Check43();
  Check44();
  Check45();
  Check46();
}

/* Kiem tra online tren frame that (goi trong L04_Input, frame da qua bo loc MAC) */
static void OnlineFrame(uint8_t *f, uint32_t len)
{
  /* 4.6: frame nay DA toi, so ham cua ban voi mo hinh tham chieu tren cung cau hinh */
  if (l04_ex[5] == EX_PASS)
  {
    uint32_t ref = Ref_Predict(&s_fcfg, f);
    uint32_t mine = FilterPredict(&s_fcfg, f);
    OnlineResult(5, mine == ref);
    if (mine == 1U) l04_pred_pass++;
    /* ref = DROP ma frame van toi: mo hinh rut gon thieu (vi du control frame), hoac vua doi cau hinh */
    if (ref == 0U && HAL_GetTick() - s_cfgTick > 300U) l04_model_miss++;
  }

  /* 4.3: hash cua MAC dich multicast / broadcast that */
  if (l04_ex[2] == EX_PASS && (f[0] & 1U))
  {
    OnlineResult(2, HashIndex(f) == Ref_Hash(f));
  }

  uint32_t type = ((uint32_t)f[12] << 8) | f[13];
  if (type != 0x0800U || len < 14U + 20U) return;
  uint8_t *ip = f + 14;
  uint32_t avail = len - 14U;
  uint32_t ihl = (uint32_t)(ip[0] & 0x0FU) * 4U;
  uint32_t totLen = ((uint32_t)ip[2] << 8) | ip[3];
  if ((ip[0] >> 4) != 4U || ihl < 20U || totLen < ihl || totLen > avail) return;

  /* 4.1: header IPv4 that, tinh ca truong checksum -> dung thi ra 0 */
  if (l04_ex[0] == EX_PASS)
  {
    uint32_t mine = InetChecksum(ip, ihl);
    OnlineResult(0, mine == Ref_Inet(ip, ihl));
    if (mine == 0U) l04_ex_ip_ok++; else l04_ex_ip_bad++;
  }

  /* 4.4: IP dich multicast -> MAC tinh ra phai trung MAC dich that tren day */
  if (l04_ex[3] == EX_PASS && ip[16] >= 224U && ip[16] <= 239U)
  {
    uint8_t m1[6], m2[6];
    uint32_t k1 = 0, k2 = 0;
    uint32_t r1 = McastHashSlot(&ip[16], m1, &k1);
    uint32_t r2 = Ref_Slot(&ip[16], m2, &k2);
    OnlineResult(3, r1 == r2 && k1 == k2 && memcmp(m1, m2, 6) == 0 && memcmp(m1, f, 6) == 0);
  }

  /* 4.5: goi UDP that, khong phan manh, co checksum: dat tam truong checksum = 0, tinh lai, tra nguyen */
  if (l04_ex[4] == EX_PASS && ip[9] == 17U && ((ip[6] & 0x3FU) | ip[7]) == 0U && totLen >= ihl + 8U)
  {
    uint8_t *udp = ip + ihl;
    uint32_t ulen = ((uint32_t)udp[4] << 8) | udp[5];
    if (ulen >= 8U && ihl + ulen <= totLen && (udp[6] | udp[7]) != 0U)
    {
      uint8_t c0 = udp[6], c1 = udp[7];
      udp[6] = 0U; udp[7] = 0U;
      uint32_t mine = UdpChecksum(&ip[12], &ip[16], udp, ulen);
      uint32_t ref = Ref_Udp(&ip[12], &ip[16], udp, ulen);
      udp[6] = c0; udp[7] = c1;
      OnlineResult(4, mine == ref);
      if (mine == (((uint32_t)c0 << 8) | c1)) l04_ex_udp_ok++;
    }
  }
}

/* ===================== Doc / giai ma thanh ghi ===================== */

static void DecodeRegs(void)
{
  uint32_t f = ETH->MACFFR;
  l04_macffr = f;
  l04_ffr.pm   = (f & ETH_MACFFR_PM)   ? 1U : 0U;
  l04_ffr.hu   = (f & ETH_MACFFR_HU)   ? 1U : 0U;
  l04_ffr.hm   = (f & ETH_MACFFR_HM)   ? 1U : 0U;
  l04_ffr.daif = (f & ETH_MACFFR_DAIF) ? 1U : 0U;
  l04_ffr.pam  = (f & ETH_MACFFR_PAM)  ? 1U : 0U;
  l04_ffr.bfd  = (f & ETH_MACFFR_BFD)  ? 1U : 0U;
  l04_ffr.pcf  = (uint8_t)((f & ETH_MACFFR_PCF) >> ETH_MACFFR_PCF_Pos);
  l04_ffr.saif = (f & ETH_MACFFR_SAIF) ? 1U : 0U;
  l04_ffr.saf  = (f & ETH_MACFFR_SAF)  ? 1U : 0U;
  l04_ffr.hpf  = (f & ETH_MACFFR_HPF)  ? 1U : 0U;
  l04_ffr.ra   = (f & ETH_MACFFR_RA)   ? 1U : 0U;
  l04_hthr = ETH->MACHTHR;
  l04_htlr = ETH->MACHTLR;

  const __IO uint32_t *hr[4] = { &ETH->MACA0HR, &ETH->MACA1HR, &ETH->MACA2HR, &ETH->MACA3HR };
  const __IO uint32_t *lr[4] = { &ETH->MACA0LR, &ETH->MACA1LR, &ETH->MACA2LR, &ETH->MACA3LR };
  for (uint32_t i = 0; i < 4U; i++)
  {
    uint32_t h = *hr[i], l = *lr[i];
    l04_maca[i].mac[0] = (uint8_t)(l);
    l04_maca[i].mac[1] = (uint8_t)(l >> 8);
    l04_maca[i].mac[2] = (uint8_t)(l >> 16);
    l04_maca[i].mac[3] = (uint8_t)(l >> 24);
    l04_maca[i].mac[4] = (uint8_t)(h);
    l04_maca[i].mac[5] = (uint8_t)(h >> 8);
    l04_maca[i].ae  = (i == 0U) ? 1U : ((h & ETH_MACA1HR_AE) ? 1U : 0U);
    l04_maca[i].sa  = (i == 0U) ? 0U : ((h & ETH_MACA1HR_SA) ? 1U : 0U);
    l04_maca[i].mbc = (i == 0U) ? 0U : (uint8_t)((h & ETH_MACA1HR_MBC) >> ETH_MACA1HR_MBC_Pos);
  }

  l04_ipco   = (ETH->MACCR & ETH_MACCR_IPCO) ? 1U : 0U;
  l04_dtcefd = (ETH->DMAOMR & ETH_DMAOMR_DTCEFD) ? 1U : 0U;

  /* Anh chup cau hinh bo loc cho bai code 4.6 */
  s_fcfg.macffr = f;
  s_fcfg.hthr = l04_hthr;
  s_fcfg.htlr = l04_htlr;
  for (uint32_t i = 0; i < 4U; i++)
  {
    for (uint32_t j = 0; j < 6U; j++) s_fcfg.mac[i][j] = l04_maca[i].mac[j];
    s_fcfg.ae[i] = l04_maca[i].ae;
    s_fcfg.sa[i] = l04_maca[i].sa;
  }

  /* Bai code 4.2: dung lai MACFFR tu cac co vua giai ma, phai trung thanh ghi that */
  if (l04_ex[1] == EX_PASS)
  {
    L04_Ffr_t c;
    c.pm = l04_ffr.pm; c.hu = l04_ffr.hu; c.hm = l04_ffr.hm; c.daif = l04_ffr.daif; c.pam = l04_ffr.pam;
    c.bfd = l04_ffr.bfd; c.pcf = l04_ffr.pcf; c.saif = l04_ffr.saif; c.saf = l04_ffr.saf; c.hpf = l04_ffr.hpf;
    c.ra = l04_ffr.ra;
    l04_ffr_rebuilt = BuildFfr(&c);
    OnlineResult(1, l04_ffr_rebuilt == f);
  }
}

static void ReadMmc(void)
{
  l04_mmc.rx_unicast   = ETH->MMCRGUFCR;
  l04_mmc.rx_crc_err   = ETH->MMCRFCECR;
  l04_mmc.rx_align_err = ETH->MMCRFAECR;
  l04_mmc.tx_good      = ETH->MMCTGFCR;
  l04_mmc.tx_1col      = ETH->MMCTGFSCCR;
  l04_mmc.tx_mcol      = ETH->MMCTGFMSCCR;
  l04_mmc.mmccr        = ETH->MMCCR;
}

/* ===================== Ham chen vao gnetif.input ===================== */

/* Kiem checksum IPv4 header va UDP (port 40004) bang phan mem, giong viec lwIP se lam neu CHECKSUM_CHECK_* = 1 */
static void CheckIpv4(const uint8_t *ip, uint32_t avail)
{
  if (avail < 20U || (ip[0] >> 4) != 4U) return;
  uint32_t ihl = (uint32_t)(ip[0] & 0x0FU) * 4U;
  uint32_t totLen = ((uint32_t)ip[2] << 8) | ip[3];
  if (ihl < 20U || ihl > avail || totLen > avail || totLen < ihl) return;

  if (Fold(SumBytes(ip, ihl, 0)) != 0xFFFFU) l04_ip_bad_sw++;   /* tong dung phai la 0xFFFF */

  /* Chup 20 byte IPv4 header cua goi ping (ICMP) toi board, de dan vao may tinh checksum trong docs */
  if (ip[9] == 1U)
  {
    for (uint32_t i = 0; i < 20U; i++) l04_last_iphdr[i] = ip[i];
  }

  if (ip[9] != 17U || totLen < ihl + 8U) return;                   /* chi xet UDP */
  const uint8_t *udp = ip + ihl;
  uint32_t dport = ((uint32_t)udp[2] << 8) | udp[3];
  uint32_t ulen  = ((uint32_t)udp[4] << 8) | udp[5];
  if (dport != L04_UDP_PORT || ulen < 8U || ihl + ulen > totLen) return;

  /* Trang thai descriptor cua frame nay: DESC0 do HAL luu lai; DESC4 doc tu descriptor vua dung
     (best effort: luu luong cao thi DMA co the da ghi de) */
  uint32_t idx = (heth.RxDescList.RxDescIdx + ETH_RX_DESC_CNT - 1U) % ETH_RX_DESC_CNT;
  l04_csum_rdes0 = heth.RxDescList.pRxLastRxDesc;
  l04_csum_rdes4 = DMARxDscrTab[idx].DESC4;

  if (udp[6] == 0U && udp[7] == 0U) return;                       /* checksum = 0: ben gui khong tinh */
  uint32_t acc = SumBytes(ip + 12, 8U, 0);                        /* pseudo-header: IP nguon + IP dich */
  acc += 17U + ulen;                                              /* 0x00, protocol 17, do dai UDP */
  acc = SumBytes(udp, ulen, acc);
  if (Fold(acc) != 0xFFFFU) l04_udp_bad_sw++;
}

static err_t L04_Input(struct pbuf *p, struct netif *inp)
{
  if (p != NULL && p->len >= 14U)
  {
    const uint8_t *f = (const uint8_t *)p->payload;
    uint32_t type = ((uint32_t)f[12] << 8) | f[13];
    static const uint8_t bc[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

    l04_sw.total++;
    for (uint32_t i = 0; i < 6U; i++) l04_last_dst[i] = f[i];
    l04_last_type = type;

    if (memcmp(f, bc, 6) == 0)                 l04_sw.bcast++;
    else if (f[0] & 0x01U)                     l04_sw.mcast++;
    else if (memcmp(f, inp->hwaddr, 6) == 0)   l04_sw.uc_mine++;
    else                                       l04_sw.uc_other++;

    if (type == 0x0800U)      { l04_sw.ipv4++; CheckIpv4(f + 14, (uint32_t)p->len - 14U); }
    else if (type == 0x0806U) { l04_sw.arp++; }
    else                      { l04_sw.other_type++; }

    OnlineFrame((uint8_t *)p->payload, p->len);   /* cham bai tap code tren frame that */
  }
  return s_prevInput(p, inp);   /* van giao cho lwIP nhu binh thuong */
}

/* ===================== UDP port 40004: tra loi ben gui ===================== */

static void L04_UdpRecv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
  (void)arg;
  const char *kind = "uc";
  if (ip4_addr_ismulticast(ip4_current_dest_addr()))                     { kind = "mc"; l04_udp_rx_mc++; }
  else if (ip4_addr_isbroadcast(ip4_current_dest_addr(), ip_current_netif())) { kind = "bc"; l04_udp_rx_bc++; }
  l04_udp_rx++;

  char txt[96];
  int n = snprintf(txt, sizeof(txt), "L04 n=%lu dst=%s ipco=%lu ffr=0x%08lX bad_sw=%lu\n",
                   (unsigned long)l04_udp_rx, kind, (unsigned long)l04_ipco,
                   (unsigned long)ETH->MACFFR, (unsigned long)l04_udp_bad_sw);
  pbuf_free(p);
  if (n <= 0) return;
  if (n >= (int)sizeof(txt)) n = (int)sizeof(txt) - 1;

  struct pbuf *q = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM);
  if (q != NULL)
  {
    memcpy(q->payload, txt, (size_t)n);
    udp_sendto(pcb, q, addr, port);
    pbuf_free(q);
  }
}

/* ===================== Lenh tu debugger ===================== */

static void ToggleFfrBit(uint32_t bit)
{
  MacRegWrite(&ETH->MACFFR, ETH->MACFFR ^ bit);
}

static void SetPerfect(uint32_t slot, int enable)
{
  __IO uint32_t *hr = (slot == 1U) ? &ETH->MACA1HR : (slot == 2U) ? &ETH->MACA2HR : &ETH->MACA3HR;
  __IO uint32_t *lr = (slot == 1U) ? &ETH->MACA1LR : (slot == 2U) ? &ETH->MACA2LR : &ETH->MACA3LR;
  if (!enable)
  {
    *hr = 0U;           /* AE = 0: bo khe nay khoi phep so sanh */
    return;
  }
  /* Ghi thanh ghi cao truoc, thap sau (giong HAL): noi dung duoc cap nhat khi ghi thanh ghi thap */
  *hr = ETH_MACA1HR_AE | ((uint32_t)l04_arg_mac[5] << 8) | l04_arg_mac[4];
  *lr = ((uint32_t)l04_arg_mac[3] << 24) | ((uint32_t)l04_arg_mac[2] << 16) |
        ((uint32_t)l04_arg_mac[1] << 8) | l04_arg_mac[0];
}

static void HandleCommand(uint32_t cmd)
{
  uint8_t mac[6];
  for (uint32_t i = 0; i < 6U; i++) mac[i] = l04_arg_mac[i];
  l04_status = 0;

  switch (cmd)
  {
    case 1: ToggleFfrBit(ETH_MACFFR_PM);  break;
    case 2: ToggleFfrBit(ETH_MACFFR_PAM); break;
    case 3: ToggleFfrBit(ETH_MACFFR_BFD); break;
    case 4: ToggleFfrBit(ETH_MACFFR_RA);  break;
    case 5:
    case 6:
      if (l04_arg_slot < 1U || l04_arg_slot > 3U) { l04_status = 1; break; }
      SetPerfect(l04_arg_slot, cmd == 5U);
      break;
    case 7:
    {
      uint32_t h = HashIndex(mac);
      l04_hash_index = h;
      if (h > 63U) { l04_status = 2; break; }
      if (h >= 32U) MacRegWrite(&ETH->MACHTHR, ETH->MACHTHR | (1UL << (h - 32U)));
      else          MacRegWrite(&ETH->MACHTLR, ETH->MACHTLR | (1UL << h));
      /* HPF = 1: van nhan dia chi perfect (MACA0 = MAC cua board) cung voi dia chi khop hash */
      MacRegWrite(&ETH->MACFFR, ETH->MACFFR | ETH_MACFFR_HPF | ((mac[0] & 1U) ? ETH_MACFFR_HM : ETH_MACFFR_HU));
      break;
    }
    case 8:
      MacRegWrite(&ETH->MACHTHR, 0U);
      MacRegWrite(&ETH->MACHTLR, 0U);
      MacRegWrite(&ETH->MACFFR, ETH->MACFFR & ~(ETH_MACFFR_HM | ETH_MACFFR_HU | ETH_MACFFR_HPF));
      break;
    case 9:  MacRegWrite(&ETH->MACCR, ETH->MACCR ^ ETH_MACCR_IPCO);    break;
    case 10: MacRegWrite(&ETH->DMAOMR, ETH->DMAOMR ^ ETH_DMAOMR_DTCEFD); break;
    case 11:
      ETH->MMCCR |= ETH_MMCCR_CR;           /* tu xoa sau 1 chu ky */
      memset((void *)&l04_sw, 0, sizeof(l04_sw));
      l04_udp_rx = l04_udp_rx_mc = l04_udp_rx_bc = 0;
      l04_udp_bad_sw = l04_ip_bad_sw = 0;
      s_lastRxUc = s_lastTx = 0;
      s_lastBc = s_lastMc = s_lastUc = s_lastUcOther = 0;
      break;
    case 12: ETH->MMCCR ^= ETH_MMCCR_MCF; break;
    case 13:
      ETH->MMCCR |= ETH_MMCCR_MCFHP;        /* chon "gan day" (almost-full) */
      ETH->MMCCR |= ETH_MMCCR_MCP;          /* nap san, bit tu xoa */
      ReadMmc();
      s_lastRxUc = l04_mmc.rx_unicast;      /* moc moi de toc do giay dau khong bi sai */
      s_lastTx = l04_mmc.tx_good;
      break;
    case 14:
      MacRegWrite(&ETH->MACFFR, 0U);
      ETH->MACA1HR = 0U; ETH->MACA2HR = 0U; ETH->MACA3HR = 0U;
      MacRegWrite(&ETH->MACHTHR, 0U);
      MacRegWrite(&ETH->MACHTLR, 0U);
      MacRegWrite(&ETH->MACCR, ETH->MACCR | ETH_MACCR_IPCO);
      MacRegWrite(&ETH->DMAOMR, ETH->DMAOMR & ~ETH_DMAOMR_DTCEFD);
      break;
    case 15:
    {
      /* Bai code 4.4 chay that: nhom IPv4 -> MAC -> bit trong bang hash */
      uint8_t ip[4], gmac[6] = { 0 };
      uint32_t mask = 0;
      for (uint32_t i = 0; i < 4U; i++) ip[i] = l04_arg_ip[i];
      if (l04_ex[3] != EX_PASS) { l04_status = 2; break; }
      uint32_t reg = McastHashSlot(ip, gmac, &mask);
      l04_slot_reg = reg;
      l04_slot_mask = mask;
      for (uint32_t i = 0; i < 6U; i++) l04_slot_mac[i] = gmac[i];
      if (reg > 1U || mask == 0U) { l04_status = 1; break; }
      if (reg == 1U) MacRegWrite(&ETH->MACHTHR, ETH->MACHTHR | mask);
      else           MacRegWrite(&ETH->MACHTLR, ETH->MACHTLR | mask);
      MacRegWrite(&ETH->MACFFR, ETH->MACFFR | ETH_MACFFR_HM | ETH_MACFFR_HPF);
      if (l04_igmp_joined)
      {
        ip4_addr_t grp;
        IP4_ADDR(&grp, ip[0], ip[1], ip[2], ip[3]);
        (void)igmp_joingroup_netif(&gnetif, &grp);   /* nhom da join thi lwIP chi tang bo dem */
      }
      break;
    }
    case 99:
      RunOffline();
      break;
    default:
      l04_status = 1;
      break;
  }
}

/* ===================== Init / MainFunction ===================== */

void L04_Init(void)
{
  /* Chen ham dem frame vao duong nhan (sau MX_LWIP_Init, gnetif.input = ethernet_input) */
  if (gnetif.input != L04_Input)
  {
    s_prevInput = gnetif.input;
    gnetif.input = L04_Input;
  }

  s_pcb = udp_new();
  if (s_pcb != NULL)
  {
    udp_bind(s_pcb, IP_ADDR_ANY, L04_UDP_PORT);
    udp_recv(s_pcb, L04_UdpRecv, NULL);
  }

  /* Tu kiem TODO bai 4.5 bang 2 vi du trong RM0090 */
  static const uint8_t ex1[6] = { 0x1F, 0x52, 0x41, 0x9C, 0xB6, 0xAF };
  static const uint8_t ex2[6] = { 0xA0, 0x0A, 0x98, 0x00, 0x00, 0x45 };
  uint32_t h1 = HashIndex(ex1), h2 = HashIndex(ex2);
  l04_hash_selftest = (h1 == 0xFFU) ? 0xFFU : ((h1 == 0x2CU && h2 == 0x07U) ? 1U : 0U);

  RunOffline();   /* cham bai tap code (vector offline) */

  s_tickDecode = s_tickRate = s_cfgTick = HAL_GetTick();
  ReadMmc();
  s_lastRxUc = l04_mmc.rx_unicast;
  s_lastTx = l04_mmc.tx_good;
  DecodeRegs();
}

void L04_MainFunction(void)
{
  if (l04_cmd != 0U)
  {
    HandleCommand(l04_cmd);
    l04_cmd = 0;
    s_cfgTick = HAL_GetTick();
    DecodeRegs();
  }

  /* Join nhom 239.1.2.3 trong lwIP khi da co IP. Chu y: chi phan mem biet nhom nay,
     ethernetif.c khong co igmp_mac_filter nen bo loc MAC van chan frame multicast. */
  if (!l04_igmp_joined && !ip4_addr_isany_val(*netif_ip4_addr(&gnetif)))
  {
    ip4_addr_t grp;
    IP4_ADDR(&grp, 239, 1, 2, 3);
    netif_set_flags(&gnetif, NETIF_FLAG_IGMP);
    igmp_start(&gnetif);
    if (igmp_joingroup_netif(&gnetif, &grp) == ERR_OK) l04_igmp_joined = 1U;
  }

  if (HAL_GetTick() - s_tickDecode >= 200U)
  {
    s_tickDecode = HAL_GetTick();
    DecodeRegs();
    ReadMmc();
  }

  if (HAL_GetTick() - s_tickRate >= 1000U)
  {
    s_tickRate = HAL_GetTick();
    ReadMmc();
    /* Phep tru khong dau van dung khi bo dem quay vong qua 0 (thu lenh 13) */
    l04_rx_uc_ps = l04_mmc.rx_unicast - s_lastRxUc;
    l04_tx_ps    = l04_mmc.tx_good - s_lastTx;
    s_lastRxUc   = l04_mmc.rx_unicast;
    s_lastTx     = l04_mmc.tx_good;

    l04_sw_bc_ps      = l04_sw.bcast - s_lastBc;
    l04_sw_mc_ps      = l04_sw.mcast - s_lastMc;
    l04_sw_uc_ps      = l04_sw.uc_mine - s_lastUc;
    l04_sw_ucother_ps = l04_sw.uc_other - s_lastUcOther;
    s_lastBc = l04_sw.bcast;
    s_lastMc = l04_sw.mcast;
    s_lastUc = l04_sw.uc_mine;
    s_lastUcOther = l04_sw.uc_other;
  }
}
