/*
 * l03_dma.c - Bai 03: quan sat vong DMA descriptor Rx/Tx cua ETH.
 * Ly thuyet: docs/lesson03-dma-descriptor.html, muc 8 la bai tap code, muc 9 la bai tap tren mach.
 *
 * Bien xem trong Live Expressions:
 *   l03_rx[4], l03_tx[4]  : anh chup tung descriptor moi 100 ms (own: 1 = DMA giu, 0 = CPU giu)
 *   l03_rx_desc0[4]       : gia tri tho DESC0 cua tung descriptor Rx (xem dang Hex)
 *   l03_hal_rx_idx        : descriptor Rx tiep theo ma CPU (HAL) se doc
 *   l03_dma_rx_idx        : descriptor Rx ma DMA dang tro toi (tu thanh ghi DMACHRDR)
 *   l03_hal_tx_idx, l03_dma_tx_idx : tuong tu cho Tx
 *   l03_rps, l03_tps      : trang thai may DMA nhan / gui (xem bang trong docs)
 *   l03_rbus              : 1 = DMA het descriptor Rx de ghi (Receive Buffer Unavailable)
 *   l03_missed            : so frame bi bo vi het descriptor (cong don)
 *   l03_rx_fps, l03_tx_fps: so frame unicast nhan / frame gui moi giay
 *
 * Bai tap code (docs muc 8), ket qua cham:
 *   l03_ex[6]             : 0 chua chay, 1 DAT, 2 SAI, 3 con TODO  (o i = bai code 3.(i+1))
 *   l03_ex_done           : so bai DAT
 *   l03_ex_bad[6]         : so thu tu vector sai dau tien (1, 2, ...), 100 = sai khi kiem tren du lieu that
 *   l03_ex_online[6]      : so lan ham cua ban da duoc kiem DUNG tren du lieu that cua board
 * Ket qua dung ham cua ban (chi hien khi bai tuong ung DAT):
 *   l03_rx_state, l03_tx_state, l03_rx_state_txt, l03_tx_state_txt  (bai code 3.2)
 *   l03_last_rx           : DESC0 cua frame vua nhan, da giai ma (bai code 3.3)
 *   l03_cpu_owned         : so descriptor Rx dang cho CPU tinh tu RxDescIdx (bai code 3.4)
 *   l03_rx_next[4], l03_tx_next[4] : descriptor ke tiep doc tu DESC3 (bai code 3.5)
 *   l03_tx_demo[2]        : 2 descriptor Tx GIA cho goi 42 + 100 byte (bai code 3.6, khong dua cho DMA)
 *
 * l03_cmd (ghi so, tu ve 0 khi xong):
 *   1  = dung lwIP trong l03_stall_ms (mac dinh 3000 ms) roi tu chay lai: khong ai lay goi khoi vong Rx
 *   2  = xoa l03_missed va l03_rbus
 *   99 = cham lai bai tap code (chay lai vector offline, xoa ket qua online)
 */
#include "l03_dma.h"
#include "app_main.h"
#include "main.h"
#include "exercise.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include <string.h>

typedef struct
{
  uint8_t  own;     /* 1 = DMA dang giu, 0 = CPU dang giu */
  uint8_t  fs;      /* first segment */
  uint8_t  ls;      /* last segment */
  uint8_t  err;     /* error summary (chi Rx) */
  uint16_t len;     /* Rx: do dai frame (bai 3.4) | Tx: do dai buffer 1 */
  uint32_t buf;     /* DESC2: dia chi buffer trong RAM */
} L03_DescView_t;

/* Ket qua giai ma DESC0 cua descriptor Rx (bai code 3.3) */
typedef struct
{
  uint8_t  own;     /* bit 31: 1 = DMA giu */
  uint8_t  fs;      /* bit 9 : first segment */
  uint8_t  ls;      /* bit 8 : last segment */
  uint8_t  es;      /* bit 15: error summary */
  uint8_t  ft;      /* bit 5 : frame type, 1 = Ethernet II (EtherType >= 0x0600) */
  uint8_t  ce;      /* bit 1 : loi CRC */
  uint8_t  oe;      /* bit 11: tran FIFO */
  uint8_t  de;      /* bit 14: descriptor error (frame dai hon buffer) */
  uint8_t  afm;     /* bit 30: loc dia chi dich that bai */
  uint8_t  vlan;    /* bit 10: frame co tag VLAN */
  uint16_t fl;      /* bit 29:16, CHI hop le khi ls = 1 */
} L03_RxStatus_t;

/* Lop trang thai cua may DMA (bai code 3.2) */
#define L03_ST_STOPPED    0U
#define L03_ST_RUNNING    1U
#define L03_ST_SUSPENDED  2U
#define L03_ST_RESERVED   3U

/* Co cho TxDescPrepare (bai code 3.6) */
#define L03_TX_FIRST      1U   /* buffer dau cua frame  -> FS */
#define L03_TX_LAST       2U   /* buffer cuoi cua frame -> LS */
#define L03_TX_IRQ        4U   /* xin ngat khi gui xong -> IC, chi dat o buffer cuoi */

#define L03_NO_DESC       0xFFU   /* "khong phai descriptor trong bang" */
#define L03_UNIMPL_U8     0xFFU   /* gia tri "chua lam" cua ham tra uint8_t */
#define L03_NEX           6U      /* so bai tap code */

extern ETH_HandleTypeDef heth;
extern struct netif gnetif;
extern ETH_DMADescTypeDef DMARxDscrTab[ETH_RX_DESC_CNT];
extern ETH_DMADescTypeDef DMATxDscrTab[ETH_TX_DESC_CNT];

volatile L03_DescView_t l03_rx[ETH_RX_DESC_CNT];
volatile L03_DescView_t l03_tx[ETH_TX_DESC_CNT];
volatile uint32_t l03_rx_desc0[ETH_RX_DESC_CNT];
volatile uint32_t l03_hal_rx_idx = 0, l03_dma_rx_idx = 0;
volatile uint32_t l03_hal_tx_idx = 0, l03_dma_tx_idx = 0;
volatile uint32_t l03_rps = 0, l03_tps = 0, l03_rbus = 0;
volatile uint32_t l03_missed = 0;
volatile uint32_t l03_rx_fps = 0, l03_tx_fps = 0;
volatile uint32_t l03_stall_ms = 3000;
volatile uint32_t l03_stalled = 0;
volatile uint32_t l03_cmd = 0;

/* Bai tap code */
volatile uint8_t  l03_ex[EX_MAX];
volatile uint8_t  l03_ex_done = 0;
volatile uint8_t  l03_ex_bad[EX_MAX];
volatile uint32_t l03_ex_online[EX_MAX];
volatile uint32_t l03_rx_state = 0xFFU, l03_tx_state = 0xFFU;
const char *volatile l03_rx_state_txt = "(lam bai code 3.2)";
const char *volatile l03_tx_state_txt = "(lam bai code 3.2)";
volatile L03_RxStatus_t l03_last_rx;
volatile uint32_t l03_cpu_owned = 0xFFU;
volatile uint32_t l03_rx_next[ETH_RX_DESC_CNT], l03_tx_next[ETH_TX_DESC_CNT];
volatile ETH_DMADescTypeDef l03_tx_demo[2];

static uint32_t s_tickSnap = 0, s_tickRate = 0, s_stallStart = 0, s_tickChain = 0;
static uint32_t s_lastRx = 0, s_lastTx = 0;
static netif_input_fn s_prevInput = NULL;
static volatile uint32_t s_hookDesc0 = 0, s_hookLen = 0, s_hookNew = 0;

/* ======================================================================
 * ===================== BAI TAP CODE ===================== (docs muc 8)
 * Moi ham duoi day con TODO. Viet xong, build, nap, roi xem l03_ex[] trong
 * Live Expressions (1 = DAT, 2 = SAI, 3 = con TODO). Ghi l03_cmd = 99 de cham lai.
 * Con TODO thi de nguyen dong "return ...UNIMPL..." de bo cham biet ban chua lam.
 * ====================================================================== */

/* ---- Bai code 3.1 (co ban) - TODO cu cua bai 3.4 tren mach ----
 * Do dai frame (byte) nam o DESC0 bit [29:16] cua descriptor Rx.
 * MACCR.CSTF = 1 nen MAC da bo 4 byte FCS cua frame Ethernet II truoc khi ghi vao RAM,
 * FL chinh la so byte DMA da ghi, HAL dua thang cho lwIP.
 * Vao: desc0. Ra: FL (0..16383). Goi y: mat na ETH_DMARXDESC_FL, dich phai 16 bit.
 * Kiem tra: 0x004A0320 -> 74 ; 0xBFFF8000 -> 16383 (bit 30, 31 khong thuoc FL). */
static uint16_t RxFrameLength(uint32_t desc0)
{
  /* TODO: dung mat na ETH_DMARXDESC_FL va dich phai 16 bit */
  (void)desc0;
  return EX_UNIMPL_U16;
}

/* 1 neu frame loi: bit ES (Error Summary) = bit 15 cua DESC0, nguoc lai 0.
 * Goi y: ETH_DMARXDESC_ES. Kiem tra: 0x00408322 -> 1 ; 0x7FFF7FFF -> 0. */
static uint8_t RxHasError(uint32_t desc0)
{
  /* TODO: kiem tra ETH_DMARXDESC_ES */
  (void)desc0;
  return L03_UNIMPL_U8;
}

/* ---- Bai code 3.2 (co ban): lop trang thai may DMA tu thanh ghi DMASR ----
 * isTx = 0: xet RPS (bit 19:17). isTx = 1: xet TPS (bit 22:20).
 * Tra ve L03_ST_STOPPED / L03_ST_RUNNING / L03_ST_SUSPENDED / L03_ST_RESERVED theo bang muc 6:
 *   RPS: 0 dung | 1,3,5,7 dang chay | 4 tam dung (het descriptor, RBUS) | 2,6 du tru
 *   TPS: 0 dung | 1,2,3,7 dang chay | 6 tam dung (binh thuong luc ranh) | 4,5 du tru
 * Goi y: ETH_DMASR_RPS / ETH_DMASR_RPS_Pos, ETH_DMASR_TPS / ETH_DMASR_TPS_Pos.
 * Chu y: so 4 voi Rx va so 6 voi Tx deu la "tam dung" nhung y nghia rat khac nhau.
 * Kiem tra: 0x00660000 (RPS 3, TPS 6) -> Rx RUNNING, Tx SUSPENDED. */
static uint32_t DmaStateClass(uint32_t dmasr, uint32_t isTx)
{
  /* TODO */
  (void)dmasr; (void)isTx;
  return EX_UNIMPL_U32;
}

/* ---- Bai code 3.3 (trung binh): giai ma tron DESC0 cua descriptor Rx ----
 * Dien MOI truong cua *st (0 hoac 1, rieng fl la so byte), tra ve 0.
 * Hai quy tac quan trong:
 *   - OWN = 1: descriptor thuoc DMA, cac bit con lai la rac cu (HAL chi SET_BIT OWN, khong xoa
 *     trang thai cu). Khi do chi dat st->own = 1, MOI truong khac = 0.
 *   - FL chi hop le o descriptor co LS = 1. LS = 0 thi st->fl = 0.
 * Goi y: ETH_DMARXDESC_OWN, _FS, _LS, _ES, _FT, _CE, _OE, _DE, _AFM, _VLAN; dung lai RxFrameLength().
 * Kiem tra: 0x004A0320 -> own 0, fs 1, ls 1, ft 1, fl 74 ; 0x804A0320 -> chi own = 1. */
static int32_t DecodeRxDesc0(uint32_t desc0, L03_RxStatus_t *st)
{
  /* TODO */
  (void)desc0; (void)st;
  return EX_UNIMPL_I32;
}

/* ---- Bai code 3.4 (trung binh): dem descriptor Rx dang cho CPU ----
 * ring: mang cnt descriptor, start: chi so CPU se doc tiep (heth.RxDescList.RxDescIdx).
 * Bat dau tu start, di lan luot start, start+1, ... (quay vong ve 0 sau cnt-1),
 * dem so descriptor LIEN TIEP co OWN = 0; gap descriptor OWN = 1 thi dung. Toi da cnt.
 * Moi frame o day nam gon trong 1 descriptor, nen day la so frame dang cho CPU lay ra.
 * Goi y: (ring[i].DESC0 & ETH_DMARXDESC_OWN), i = (start + k) % cnt.
 * Kiem tra: OWN = {1,0,0,0}, start 1 -> 3 ; OWN = {0,0,1,0}, start 3 -> 3 (quay vong 3 -> 0 -> 1). */
static uint32_t RxReadyCount(const ETH_DMADescTypeDef *ring, uint32_t cnt, uint32_t start)
{
  /* TODO */
  (void)ring; (void)cnt; (void)start;
  return EX_UNIMPL_U32;
}

/* ---- Bai code 3.5 (trung binh): di theo chain DESC3 ----
 * Che do chain (RCH/TCH = 1): DESC3 cua base[idx] chua DIA CHI descriptor ke tiep.
 * Doi dia chi do ra chi so trong mang base[0..cnt-1] va tra ve chi so.
 * Tra L03_NO_DESC (0xFF) neu: idx >= cnt, dia chi nam ngoai mang, hoac khong tro dung
 * dau mot phan tu (lech khoi boi so cua sizeof(ETH_DMADescTypeDef) = 40 byte).
 * Goi y: uint32_t a = base[idx].DESC3, b = (uint32_t)base; off = a - b; kiem tra a >= b,
 * off % sizeof(...) == 0, off / sizeof(...) < cnt. Khong duoc giai bang "idx + 1".
 * Kiem tra tren board: vong Rx/Tx that cua HAL cho 0->1->2->3->0. */
static uint32_t NextDescIndex(const ETH_DMADescTypeDef *base, uint32_t cnt, uint32_t idx)
{
  /* TODO */
  (void)base; (void)cnt; (void)idx;
  return EX_UNIMPL_U32;
}

/* ---- Bai code 3.6 (nang cao): chuan bi mot descriptor Tx (KHONG giao cho DMA) ----
 * d: descriptor Tx (o day luon la descriptor GIA trong RAM, bo cham khong bao gio dua cho DMA).
 * buf, len: dia chi va do dai buffer. flags: to hop L03_TX_FIRST / L03_TX_LAST / L03_TX_IRQ.
 * Tra 1 (tu choi, KHONG sua gi) neu: d->DESC0 dang co OWN = 1 (DMA dang giu), hoac len = 0,
 * hoac len > ETH_DMATXDESC_TBS1 (8191). Nguoc lai dien roi tra 0:
 *   DESC0 = (TCH cu giu nguyen) | CIC = 11 (ETH_DMATXDESC_CIC_TCPUDPICMP_FULL)
 *           | FS neu FIRST | LS neu LAST | IC neu LAST va IRQ.  Moi bit khac = 0, OWN = 0.
 *   DESC1 = chi thay truong TBS1 bang len, giu nguyen cac bit khac (TBS2).
 *   DESC2 = buf.  DESC3 giu nguyen (dia chi descriptor ke tiep).
 * Goi y: xem ETH_Prepare_Tx_Descriptors() trong stm32f4xx_hal_eth.c. Dat OWN la buoc cuoi cung,
 * va o bai nay ta dung lai truoc buoc do. */
static uint32_t TxDescPrepare(ETH_DMADescTypeDef *d, uint32_t buf, uint32_t len, uint32_t flags)
{
  /* TODO */
  (void)d; (void)buf; (void)len; (void)flags;
  return EX_UNIMPL_U32;
}

/* ===================== HET PHAN BAI TAP CODE ===================== */

/* ===================== Code tham chieu (dung cho kiem tra online) ===================== */

static uint32_t Ref_StateClass(uint32_t dmasr, uint32_t isTx)
{
  static const uint8_t rps[8] = { 0, 1, 3, 1, 2, 1, 3, 1 };
  static const uint8_t tps[8] = { 0, 1, 1, 1, 3, 3, 2, 1 };
  return isTx ? tps[(dmasr >> ETH_DMASR_TPS_Pos) & 7U] : rps[(dmasr >> ETH_DMASR_RPS_Pos) & 7U];
}

static void Ref_Decode(uint32_t d, L03_RxStatus_t *st)
{
  memset(st, 0, sizeof(*st));
  if (d & ETH_DMARXDESC_OWN) { st->own = 1U; return; }
  st->fs   = (d >> 9) & 1U;
  st->ls   = (d >> 8) & 1U;
  st->es   = (d >> 15) & 1U;
  st->ft   = (d >> 5) & 1U;
  st->ce   = (d >> 1) & 1U;
  st->oe   = (d >> 11) & 1U;
  st->de   = (d >> 14) & 1U;
  st->afm  = (d >> 30) & 1U;
  st->vlan = (d >> 10) & 1U;
  st->fl   = st->ls ? (uint16_t)((d >> 16) & 0x3FFFU) : 0U;
}

static uint32_t Ref_Ready(const ETH_DMADescTypeDef *ring, uint32_t cnt, uint32_t start)
{
  uint32_t c = 0;
  while (c < cnt && (ring[(start + c) % cnt].DESC0 & ETH_DMARXDESC_OWN) == 0U) c++;
  return c;
}

static uint32_t Ref_Next(const ETH_DMADescTypeDef *base, uint32_t cnt, uint32_t idx)
{
  if (idx >= cnt) return L03_NO_DESC;
  uint32_t a = base[idx].DESC3;
  for (uint32_t i = 0; i < cnt; i++)
  {
    if (a == (uint32_t)&base[i]) return i;
  }
  return L03_NO_DESC;
}

static int SameStatus(const L03_RxStatus_t *a, const L03_RxStatus_t *b)
{
  return a->own == b->own && a->fs == b->fs && a->ls == b->ls && a->es == b->es && a->ft == b->ft &&
         a->ce == b->ce && a->oe == b->oe && a->de == b->de && a->afm == b->afm && a->vlan == b->vlan &&
         a->fl == b->fl;
}

/* ===================== Bo cham ===================== */

static void Grade(uint32_t i, int unimpl, uint32_t badVec)
{
  Ex_Set(&l03_ex[i], unimpl, badVec == 0U);
  l03_ex_bad[i] = unimpl ? 0U : (uint8_t)badVec;
  l03_ex_done = Ex_CountPass(l03_ex, L03_NEX);
}

/* Kiem tra online that bai: chi ha bac bai da DAT offline */
static void OnlineResult(uint32_t i, int ok)
{
  if (l03_ex[i] != EX_PASS) return;
  if (ok) { l03_ex_online[i]++; return; }
  l03_ex[i] = EX_FAIL;
  l03_ex_bad[i] = 100U;
  l03_ex_done = Ex_CountPass(l03_ex, L03_NEX);
}

static ETH_DMADescTypeDef s_fake[ETH_RX_DESC_CNT];   /* vong GIA trong RAM: DMA khong bao gio thay */
static ETH_DMADescTypeDef s_snap[ETH_RX_DESC_CNT];   /* ban chup DESC0 cua vong Rx that */

static void Check31(void)
{
  static const struct { uint32_t d0; uint16_t fl; uint8_t es; } V[] = {
    { 0x004A0320UL, 74U, 0U },
    { 0x05EA0320UL, 1514U, 0U },
    { 0x00408322UL, 64U, 1U },
    { 0x80000000UL, 0U, 0U },
    { 0xBFFF8000UL, 16383U, 1U },
    { 0x7FFF7FFFUL, 16383U, 0U },
  };
  uint32_t bad = 0;
  for (uint32_t k = 0; k < sizeof(V) / sizeof(V[0]); k++)
  {
    uint16_t fl = RxFrameLength(V[k].d0);
    uint8_t es = RxHasError(V[k].d0);
    if (fl == EX_UNIMPL_U16 || es == L03_UNIMPL_U8) { Grade(0, 1, 0); return; }
    if (bad == 0U && (fl != V[k].fl || es != V[k].es)) bad = k + 1U;
  }
  Grade(0, 0, bad);
}

static void Check32(void)
{
  static const struct { uint32_t sr; uint8_t rx, tx; } V[] = {
    { 0x00660000UL, 1U, 2U },   /* RPS 3, TPS 6: binh thuong luc ranh */
    { 0x006900C0UL, 2U, 2U },   /* RPS 4 (RBUS), TPS 6 */
    { 0x00000000UL, 0U, 0U },   /* ca hai dung */
    { 0x003E0004UL, 1U, 1U },   /* RPS 7, TPS 3 */
    { 0x007A0000UL, 1U, 1U },   /* RPS 5, TPS 7 */
    { 0x00120000UL, 1U, 1U },   /* RPS 1, TPS 1 */
    { 0x00440000UL, 3U, 3U },   /* RPS 2, TPS 4: du tru */
    { 0xF85C0000UL, 3U, 3U },   /* RPS 6, TPS 5: du tru, bit cao khac = 1 */
    { 0x00262000UL, 1U, 1U },   /* RPS 3, TPS 2 */
    { 0x00090080UL, 2U, 0U },   /* RPS 4, TPS 0 */
  };
  uint32_t bad = 0;
  for (uint32_t k = 0; k < sizeof(V) / sizeof(V[0]); k++)
  {
    uint32_t rx = DmaStateClass(V[k].sr, 0U), tx = DmaStateClass(V[k].sr, 1U);
    if (rx == EX_UNIMPL_U32 || tx == EX_UNIMPL_U32) { Grade(1, 1, 0); return; }
    if (bad == 0U && (rx != V[k].rx || tx != V[k].tx)) bad = k + 1U;
  }
  Grade(1, 0, bad);
}

static void Check33(void)
{
  static const struct { uint32_t d0; L03_RxStatus_t st; } V[] = {
    /*                own fs ls es ft ce oe de afm vlan fl */
    { 0x004A0320UL, { 0, 1, 1, 0, 1, 0, 0, 0, 0, 0, 74 } },     /* ping 32 byte, khong loi */
    { 0x804A0320UL, { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },      /* OWN = 1: rac cu, bo qua het */
    { 0x00408322UL, { 0, 1, 1, 1, 1, 1, 0, 0, 0, 0, 64 } },     /* loi CRC */
    { 0x05EA0220UL, { 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0 } },      /* LS = 0: FL chua hop le */
    { 0x05EA0100UL, { 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1514 } },   /* chi LS */
    { 0x40424B20UL, { 0, 1, 1, 0, 1, 0, 1, 1, 1, 0, 66 } },     /* AFM, OE, DE (ES = 0) */
    { 0x00004A00UL, { 0, 1, 0, 0, 0, 0, 1, 1, 0, 0, 0 } },
    { 0x07D2C920UL, { 0, 0, 1, 1, 1, 0, 1, 1, 0, 0, 2002 } },
  };
  uint32_t bad = 0;
  for (uint32_t k = 0; k < sizeof(V) / sizeof(V[0]); k++)
  {
    L03_RxStatus_t st;
    memset(&st, 0xAA, sizeof(st));          /* rac: truong nao quen dien se bi phat hien */
    int32_t r = DecodeRxDesc0(V[k].d0, &st);
    if (r == EX_UNIMPL_I32) { Grade(2, 1, 0); return; }
    if (bad == 0U && (r != 0 || !SameStatus(&st, &V[k].st))) bad = k + 1U;
  }
  Grade(2, 0, bad);
}

static void Check34(void)
{
  static const struct { uint8_t own[4]; uint8_t start; uint8_t ans; } V[] = {
    { { 1, 1, 1, 1 }, 0U, 0U },
    { { 0, 1, 1, 1 }, 0U, 1U },
    { { 0, 0, 1, 1 }, 1U, 1U },
    { { 1, 0, 0, 0 }, 1U, 3U },
    { { 0, 0, 1, 0 }, 3U, 3U },
    { { 0, 0, 0, 0 }, 2U, 4U },
    { { 1, 1, 1, 0 }, 3U, 1U },
    { { 1, 0, 1, 1 }, 0U, 0U },
  };
  uint32_t bad = 0;
  for (uint32_t k = 0; k < sizeof(V) / sizeof(V[0]); k++)
  {
    for (uint32_t i = 0; i < 4U; i++)
    {
      /* bit trang thai cu (FL, FS, LS...) van con, chi OWN quyet dinh */
      s_fake[i].DESC0 = (V[k].own[i] ? ETH_DMARXDESC_OWN : 0U) | 0x004A0320UL;
    }
    uint32_t r = RxReadyCount(s_fake, 4U, V[k].start);
    if (r == EX_UNIMPL_U32) { Grade(3, 1, 0); return; }
    if (bad == 0U && r != V[k].ans) bad = k + 1U;
  }
  Grade(3, 0, bad);
}

static void Check35(void)
{
  const uint32_t sz = sizeof(ETH_DMADescTypeDef);
  uint32_t bad = 0, k = 0, r;
  /* Chain xao tron: 0 -> 2 -> 1 -> 3 -> 0 */
  s_fake[0].DESC3 = (uint32_t)&s_fake[2];
  s_fake[2].DESC3 = (uint32_t)&s_fake[1];
  s_fake[1].DESC3 = (uint32_t)&s_fake[3];
  s_fake[3].DESC3 = (uint32_t)&s_fake[0];
  static const uint8_t expect[4] = { 2U, 3U, 1U, 0U };
  for (uint32_t i = 0; i < 4U; i++)
  {
    r = NextDescIndex(s_fake, 4U, i);
    if (r == EX_UNIMPL_U32) { Grade(4, 1, 0); return; }
    k++;
    if (bad == 0U && r != expect[i]) bad = k;
  }
  /* Cac truong hop phai tra L03_NO_DESC */
  const uint32_t badAddr[4] = {
    (uint32_t)&s_fake[1] + 4U,     /* lech vao giua phan tu */
    (uint32_t)&s_fake[0] + 4U * sz,/* ngay sau phan tu cuoi */
    0U,                            /* NULL */
    (uint32_t)&s_fake[0] - sz,     /* ngay truoc phan tu dau */
  };
  for (uint32_t i = 0; i < 4U; i++)
  {
    s_fake[2].DESC3 = badAddr[i];
    r = NextDescIndex(s_fake, 4U, 2U);
    k++;
    if (bad == 0U && r != L03_NO_DESC) bad = k;
  }
  r = NextDescIndex(s_fake, 4U, 4U);   /* idx ngoai mang */
  k++;
  if (bad == 0U && r != L03_NO_DESC) bad = k;
  Grade(4, 0, bad);
}

static void Check36(void)
{
  static const struct { uint32_t in[4]; uint32_t buf, len, flags, ret; uint32_t out[4]; } V[] = {
    { {0x30108000UL,0x00050000UL,0x00000000UL,0x2000A000UL}, 0x20001000UL, 42U, 1U, 0U, {0x10D00000UL,0x0005002AUL,0x20001000UL,0x2000A000UL} },
    { {0x00100000UL,0x00000000UL,0x00000000UL,0x2000A000UL}, 0x20002000UL, 100U, 2U, 0U, {0x20D00000UL,0x00000064UL,0x20002000UL,0x2000A000UL} },
    { {0x00D00000UL,0x00001FFFUL,0x00000000UL,0x2000A028UL}, 0x20003000UL, 74U, 7U, 0U, {0x70D00000UL,0x0000004AUL,0x20003000UL,0x2000A028UL} },
    { {0x00100000UL,0x00000000UL,0x00000000UL,0x2000A000UL}, 0x20003000UL, 74U, 5U, 0U, {0x10D00000UL,0x0000004AUL,0x20003000UL,0x2000A000UL} },
    { {0x90100000UL,0x0000002AUL,0x20001000UL,0x2000A000UL}, 0x20004000UL, 60U, 3U, 1U, {0x90100000UL,0x0000002AUL,0x20001000UL,0x2000A000UL} },
    { {0x00100000UL,0x00000000UL,0x00000000UL,0x2000A000UL}, 0x20004000UL, 0U, 3U, 1U, {0x00100000UL,0x00000000UL,0x00000000UL,0x2000A000UL} },
    { {0x00100000UL,0x00000000UL,0x00000000UL,0x2000A000UL}, 0x20004000UL, 8192U, 3U, 1U, {0x00100000UL,0x00000000UL,0x00000000UL,0x2000A000UL} },
  };
  static ETH_DMADescTypeDef fake;   /* descriptor GIA, khong nam trong vong Tx that */
  uint32_t bad = 0;
  for (uint32_t k = 0; k < sizeof(V) / sizeof(V[0]); k++)
  {
    fake.DESC0 = V[k].in[0]; fake.DESC1 = V[k].in[1]; fake.DESC2 = V[k].in[2]; fake.DESC3 = V[k].in[3];
    uint32_t r = TxDescPrepare(&fake, V[k].buf, V[k].len, V[k].flags);
    if (r == EX_UNIMPL_U32) { Grade(5, 1, 0); return; }
    if (bad == 0U && (r != V[k].ret || fake.DESC0 != V[k].out[0] || fake.DESC1 != V[k].out[1] ||
                      fake.DESC2 != V[k].out[2] || fake.DESC3 != V[k].out[3])) bad = k + 1U;
  }
  Grade(5, 0, bad);
}

/* Minh hoa bai 3.6: goi UDP gom pbuf header 42 byte + pbuf du lieu 100 byte, nhu muc 4 cua docs.
   Hai descriptor GIA, chain voi nhau, KHONG bao gio duoc giao cho DMA. */
static void BuildTxDemo(void)
{
  static uint8_t hdr[42], data[100];
  static ETH_DMADescTypeDef d[2];
  memset(d, 0, sizeof(d));
  d[0].DESC0 = ETH_DMATXDESC_TCH; d[0].DESC3 = (uint32_t)&d[1];
  d[1].DESC0 = ETH_DMATXDESC_TCH; d[1].DESC3 = (uint32_t)&d[0];
  if (l03_ex[5] == EX_PASS)
  {
    (void)TxDescPrepare(&d[0], (uint32_t)hdr, sizeof(hdr), L03_TX_FIRST);
    (void)TxDescPrepare(&d[1], (uint32_t)data, sizeof(data), L03_TX_LAST);
  }
  for (uint32_t i = 0; i < 2U; i++)
  {
    l03_tx_demo[i].DESC0 = d[i].DESC0; l03_tx_demo[i].DESC1 = d[i].DESC1;
    l03_tx_demo[i].DESC2 = d[i].DESC2; l03_tx_demo[i].DESC3 = d[i].DESC3;
  }
}

static void RunOffline(void)
{
  for (uint32_t i = 0; i < EX_MAX; i++) { l03_ex[i] = EX_NOT_RUN; l03_ex_bad[i] = 0U; l03_ex_online[i] = 0U; }
  Check31();
  Check32();
  Check33();
  Check34();
  Check35();
  Check36();
  BuildTxDemo();
}

/* Kiem tra tren du lieu that, goi moi 100 ms */
static void RunOnline(uint32_t dmasr)
{
  /* 3.1 va 3.3: DESC0 cua frame vua giao cho lwIP (HAL luu o pRxLastRxDesc) so voi pbuf that */
  if (s_hookNew)
  {
    uint32_t d = s_hookDesc0, len = s_hookLen;
    s_hookNew = 0U;
    if (l03_ex[0] == EX_PASS)
    {
      OnlineResult(0, RxFrameLength(d) == len && RxHasError(d) == ((d & ETH_DMARXDESC_ES) ? 1U : 0U));
    }
    if (l03_ex[2] == EX_PASS)
    {
      L03_RxStatus_t a, b;
      memset(&a, 0xAA, sizeof(a));
      Ref_Decode(d, &b);
      int ok = (DecodeRxDesc0(d, &a) == 0) && SameStatus(&a, &b) && (a.fl == len);
      OnlineResult(2, ok);
      if (ok)
      {
        l03_last_rx.own = a.own; l03_last_rx.fs = a.fs; l03_last_rx.ls = a.ls; l03_last_rx.es = a.es;
        l03_last_rx.ft = a.ft; l03_last_rx.ce = a.ce; l03_last_rx.oe = a.oe; l03_last_rx.de = a.de;
        l03_last_rx.afm = a.afm; l03_last_rx.vlan = a.vlan; l03_last_rx.fl = a.fl;
      }
    }
  }

  /* 3.2: DMASR that */
  if (l03_ex[1] == EX_PASS)
  {
    static const char *const NAME[4] = { "STOPPED", "RUNNING", "SUSPENDED", "RESERVED" };
    uint32_t rx = DmaStateClass(dmasr, 0U), tx = DmaStateClass(dmasr, 1U);
    int ok = (rx == Ref_StateClass(dmasr, 0U)) && (tx == Ref_StateClass(dmasr, 1U));
    OnlineResult(1, ok);
    if (ok) { l03_rx_state = rx; l03_tx_state = tx; l03_rx_state_txt = NAME[rx & 3U]; l03_tx_state_txt = NAME[tx & 3U]; }
  }

  /* 3.4: chup DESC0 cua vong Rx that cung luc voi RxDescIdx, roi dem tren ban chup */
  if (l03_ex[3] == EX_PASS)
  {
    uint32_t start = heth.RxDescList.RxDescIdx;
    for (uint32_t i = 0; i < ETH_RX_DESC_CNT; i++) s_snap[i].DESC0 = DMARxDscrTab[i].DESC0;
    uint32_t mine = RxReadyCount(s_snap, ETH_RX_DESC_CNT, start);
    int ok = (mine == Ref_Ready(s_snap, ETH_RX_DESC_CNT, start));
    OnlineResult(3, ok);
    if (ok) l03_cpu_owned = mine;
  }
}

/* 3.5: di theo DESC3 cua vong Rx va Tx that (HAL noi chain luc khoi tao), goi moi 1 s */
static void RunOnlineChain(void)
{
  if (l03_ex[4] != EX_PASS) return;
  int ok = 1;
  for (uint32_t i = 0; i < ETH_RX_DESC_CNT; i++)
  {
    uint32_t r = NextDescIndex(DMARxDscrTab, ETH_RX_DESC_CNT, i);
    if (r != Ref_Next(DMARxDscrTab, ETH_RX_DESC_CNT, i)) ok = 0;
    l03_rx_next[i] = r;
  }
  for (uint32_t i = 0; i < ETH_TX_DESC_CNT; i++)
  {
    uint32_t r = NextDescIndex(DMATxDscrTab, ETH_TX_DESC_CNT, i);
    if (r != Ref_Next(DMATxDscrTab, ETH_TX_DESC_CNT, i)) ok = 0;
    l03_tx_next[i] = r;
  }
  OnlineResult(4, ok);
}

/* Chen vao gnetif.input: ghi lai DESC0 cua frame vua nhan va do dai pbuf ma lwIP nhan duoc */
static err_t L03_Input(struct pbuf *p, struct netif *inp)
{
  if (p != NULL)
  {
    s_hookDesc0 = heth.RxDescList.pRxLastRxDesc;   /* HAL_ETH_ReadData luu DESC0 co LS cua frame nay */
    s_hookLen = p->tot_len;
    s_hookNew = 1U;
  }
  return s_prevInput(p, inp);
}

/* ================================================================== */

/* Doi dia chi descriptor (thanh ghi DMACHxDR) ra chi so trong mang */
static uint32_t DescIndex(uint32_t addr, const ETH_DMADescTypeDef *base, uint32_t cnt)
{
  for (uint32_t i = 0; i < cnt; i++)
  {
    if (addr == (uint32_t)&base[i]) return i;
  }
  return 0xFFU;   /* DMA dang tro ra ngoai mang (vi du chua khoi dong) */
}

static void Snapshot(void)
{
  for (uint32_t i = 0; i < ETH_RX_DESC_CNT; i++)
  {
    uint32_t d0 = DMARxDscrTab[i].DESC0;
    uint16_t fl = RxFrameLength(d0);
    uint8_t es = RxHasError(d0);
    l03_rx_desc0[i] = d0;
    l03_rx[i].own = (d0 & ETH_DMARXDESC_OWN) ? 1U : 0U;
    l03_rx[i].fs  = (d0 & ETH_DMARXDESC_FS) ? 1U : 0U;
    l03_rx[i].ls  = (d0 & ETH_DMARXDESC_LS) ? 1U : 0U;
    l03_rx[i].err = (es == L03_UNIMPL_U8) ? 0U : es;    /* con TODO thi hien 0 */
    l03_rx[i].len = (fl == EX_UNIMPL_U16) ? 0U : fl;
    l03_rx[i].buf = DMARxDscrTab[i].DESC2;
  }
  for (uint32_t i = 0; i < ETH_TX_DESC_CNT; i++)
  {
    uint32_t d0 = DMATxDscrTab[i].DESC0;
    l03_tx[i].own = (d0 & ETH_DMATXDESC_OWN) ? 1U : 0U;
    l03_tx[i].fs  = (d0 & ETH_DMATXDESC_FS) ? 1U : 0U;
    l03_tx[i].ls  = (d0 & ETH_DMATXDESC_LS) ? 1U : 0U;
    l03_tx[i].err = 0;
    l03_tx[i].len = (uint16_t)(DMATxDscrTab[i].DESC1 & ETH_DMATXDESC_TBS1);
    l03_tx[i].buf = DMATxDscrTab[i].DESC2;
  }

  l03_hal_rx_idx = heth.RxDescList.RxDescIdx;
  l03_hal_tx_idx = heth.TxDescList.CurTxDesc;
  l03_dma_rx_idx = DescIndex(ETH->DMACHRDR, DMARxDscrTab, ETH_RX_DESC_CNT);
  l03_dma_tx_idx = DescIndex(ETH->DMACHTDR, DMATxDscrTab, ETH_TX_DESC_CNT);

  uint32_t sr = ETH->DMASR;
  l03_rps = (sr >> ETH_DMASR_RPS_Pos) & 0x7U;
  l03_tps = (sr >> ETH_DMASR_TPS_Pos) & 0x7U;
  if (sr & ETH_DMASR_RBUS) l03_rbus = 1U;   /* giu lai de kip nhin thay; xoa bang l03_cmd = 2 */

  /* DMAMFBOCR tu xoa ve 0 moi lan doc nen phai cong don */
  l03_missed += ETH->DMAMFBOCR & ETH_DMAMFBOCR_MFC;

  RunOnline(sr);
}

void L03_Init(void)
{
  s_tickSnap = s_tickRate = s_tickChain = HAL_GetTick();
  s_lastRx = ETH->MMCRGUFCR;
  s_lastTx = ETH->MMCTGFCR;

  /* Chen ham quan sat vao duong nhan (sau MX_LWIP_Init). Van goi tiep ham cu, khong doi hanh vi. */
  if (gnetif.input != L03_Input)
  {
    s_prevInput = gnetif.input;
    gnetif.input = L03_Input;
  }

  for (uint32_t i = 0; i < ETH_RX_DESC_CNT; i++) l03_rx_next[i] = L03_NO_DESC;
  for (uint32_t i = 0; i < ETH_TX_DESC_CNT; i++) l03_tx_next[i] = L03_NO_DESC;
  RunOffline();
}

void L03_MainFunction(void)
{
  switch (l03_cmd)
  {
    case 1:
      App_SetNetworkStackRunning(false);
      l03_stalled = 1U;
      s_stallStart = HAL_GetTick();
      break;
    case 2:
      l03_missed = 0;
      l03_rbus = 0;
      ETH->DMASR = ETH_DMASR_RBUS;   /* bit trang thai DMASR xoa bang cach ghi 1 */
      break;
    case 99:
      RunOffline();
      break;
    default:
      break;
  }
  l03_cmd = 0;

  if (l03_stalled && (HAL_GetTick() - s_stallStart >= l03_stall_ms))
  {
    l03_stalled = 0U;
    App_SetNetworkStackRunning(true);   /* HAL_ETH_ReadData se lay goi ra va tra descriptor cho DMA */
  }

  if (HAL_GetTick() - s_tickSnap >= 100U)
  {
    s_tickSnap = HAL_GetTick();
    Snapshot();
  }

  if (HAL_GetTick() - s_tickChain >= 1000U)
  {
    s_tickChain = HAL_GetTick();
    RunOnlineChain();
  }

  if (HAL_GetTick() - s_tickRate >= 1000U)
  {
    uint32_t rx = ETH->MMCRGUFCR, tx = ETH->MMCTGFCR;
    s_tickRate = HAL_GetTick();
    l03_rx_fps = rx - s_lastRx;
    l03_tx_fps = tx - s_lastTx;
    s_lastRx = rx;
    s_lastTx = tx;
  }
}
