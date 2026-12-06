/*
 * l02_autoneg.c - Bai 02: auto-negotiation, ep toc do, duplex mismatch, theo doi link.
 * Ly thuyet: docs/lesson02-autoneg-link.html, muc 8 la bai tap code, muc 9 la bai tap tren mach.
 *
 * Bien xem trong Live Expressions (dang Hex cho cac thanh ghi):
 *   l02_anar, l02_anlpar, l02_aner   : ta quang ba gi, switch quang ba gi
 *   l02_common                       : cac che do ca hai cung co (bit 5..8 cua ANAR)
 *   l02_expected                     : ket qua theo bang uu tien (2=100FD 3=100HD 4=10FD 5=10HD 1=khong co)
 *   l02_phy_mode                     : PHY dang chay che do nao (doc tu PHYSCSR), cung ma so
 *   l02_mac_mode                     : MAC STM32 dang cau hinh che do nao (doc tu MACCR), cung ma so
 *   l02_mac_matches_phy              : 1 = MAC va PHY khop nhau
 *   l02_an_time_ms                   : thoi gian tu luc restart AN (hoac cam cap) toi khi link len
 *   l02_link_down_cnt / l02_link_up_cnt
 *   l02_rx_crc_err, l02_rx_align_err : tang khi bi duplex mismatch va co tai nang
 *
 * l02_cmd (ghi so, tu ve 0 khi xong):
 *   1 = chi quang ba 10M (ANAR = 0x0061) roi restart AN
 *   2 = chi quang ba 100M (ANAR = 0x0181) roi restart AN
 *   3 = quang ba day du (ANAR = 0x01E1), bat lai AN va restart  <- dung lenh nay de tro ve binh thuong
 *   4 = tat AN, ep 100M full-duplex (BCR = 0x2100)  -> thi nghiem duplex mismatch
 *   5 = tat AN, ep 100M half-duplex (BCR = 0x2000)
 *   6 = chi restart AN (giu nguyen ANAR)
 *  99 = cham lai toan bo bai tap code (offline + online)
 *
 * Bai tap code (khu vuc "BAI TAP CODE" ben duoi), ket qua cham:
 *   l02_ex[0..5] : 0 chua chay, 1 DAT, 2 SAI, 3 con TODO;  l02_ex_done : so bai DAT (toi da 6)
 *     [0] Anar_Build        (offline)            [3] Mac_ExpectedMaccr (offline + online)
 *     [1] An_Resolve        (offline + online)   [4] Bsr_LinkEvent     (offline)
 *     [2] Physcsr_ToMode    (offline + online)   [5] Duplex_Check      (offline + online, nang cao)
 *   Khi bai DAT, module dung ham cua ban thay cho code tham chieu:
 *     [0] -> gia tri ANAR cua lenh 1 va 3       [3] -> l02_mac_matches_phy
 *     [1] -> l02_expected                       [4] -> l02_link_down_cnt / up_cnt / l02_flap_cnt
 *     [2] -> l02_phy_mode                       [5] -> l02_duplex_warn (0 OK, 1 nghi ngo, 2 rat co the mismatch)
 */
#include "l02_autoneg.h"
#include "exercise.h"
#include "phy.h"
#include "main.h"

/* Bit trong ANAR / ANLPAR */
#define AN_10HD    (1U << 5)
#define AN_10FD    (1U << 6)
#define AN_100HD   (1U << 7)
#define AN_100FD   (1U << 8)
#define AN_TECH    (AN_10HD | AN_10FD | AN_100HD | AN_100FD)

/* Bit trong BCR / BSR */
#define BCR_SPEED100   (1U << 13)
#define BCR_AN_EN      (1U << 12)
#define BCR_AN_RESTART (1U << 9)
#define BCR_FULLDUPLEX (1U << 8)
#define BSR_AN_DONE    (1U << 5)
#define BSR_LINK       (1U << 2)

/* Ma che do: giong LAN8742_STATUS_* de so sanh voi dbg_link_state */
enum { MODE_NONE = 1, MODE_100FD = 2, MODE_100HD = 3, MODE_10FD = 4, MODE_10HD = 5 };

volatile uint16_t l02_anar = 0, l02_anlpar = 0, l02_aner = 0, l02_bcr = 0, l02_bsr = 0, l02_physcsr = 0;
volatile uint16_t l02_common = 0;
volatile uint32_t l02_expected = 0;
volatile uint32_t l02_phy_mode = 0;
volatile uint32_t l02_mac_mode = 0;
volatile uint32_t l02_mac_matches_phy = 0;
volatile uint32_t l02_partner_an_able = 0;   /* ANER bit0: doi phuong co chay AN */
volatile uint32_t l02_parallel_fault = 0;    /* ANER bit4: parallel detection fault */
volatile uint32_t l02_an_time_ms = 0;
volatile uint32_t l02_link_down_cnt = 0;
volatile uint32_t l02_link_up_cnt = 0;
volatile uint32_t l02_rx_crc_err = 0;
volatile uint32_t l02_rx_align_err = 0;
volatile uint32_t l02_tx_collision = 0;      /* chi tang khi MAC chay half-duplex */
volatile uint32_t l02_cmd = 0;
volatile int32_t  l02_last_err = 0;
volatile uint32_t l02_flap_cnt = 0;          /* so lan rot link ngan ma lan doc thu 2 da thay link len lai */
volatile uint32_t l02_duplex_warn = 0;       /* 0 OK, 1 cau hinh co nguy co mismatch, 2 nguy co + co loi CRC/align */

/* Bai tap code */
volatile uint8_t  l02_ex[EX_MAX];
volatile uint8_t  l02_ex_done = 0;

/* Ma su kien link (bai code 2.5) */
enum { LINK_EV_NONE = 0, LINK_EV_DOWN = 1, LINK_EV_UP = 2, LINK_EV_FLAP = 3 };

/* ===================== BAI TAP CODE ===================== */
/*
 * Moi ham duoi day dang tra ve EX_UNIMPL_U32 ("chua lam"). Xoa dong do va viet code cua ban.
 * Nap lai roi xem l02_ex[] trong Live Expressions (hoac ghi l02_cmd = 99 de cham lai).
 * Ma che do dung chung: MODE_NONE = 1, MODE_100FD = 2, MODE_100HD = 3, MODE_10FD = 4, MODE_10HD = 5.
 */

/*
 * Bai code 2.1 (co ban) - Tao gia tri ANAR.
 * Vao : maxSpeed = 10 hoac 100 (Mbps); fullDuplex != 0 thi quang ba ca full-duplex; pause != 0 thi bat bit 10.
 * Ra  : ANAR = selector 00001 + cac bit AN_10HD/AN_10FD/AN_100HD/AN_100FD phu hop + bit Pause.
 *       Quang ba MOI che do <= maxSpeed (100 thi co ca 10). maxSpeed khac 10/100 -> tra 0x0001.
 *       Vi du: (100, 1, 0) -> 0x01E1, (10, 1, 0) -> 0x0061.
 * Xem : l02_ex[0]. Khi DAT, lenh l02_cmd = 1 va 3 dung Anar_Build(10,1,0) va Anar_Build(100,1,0).
 */
static uint32_t Anar_Build(uint32_t maxSpeed, uint8_t fullDuplex, uint8_t pause)
{
  /* TODO: viet code o day */
  (void)maxSpeed; (void)fullDuplex; (void)pause;
  return EX_UNIMPL_U32;
}

/*
 * Bai code 2.2 (co ban) - Ket qua thoa thuan theo bang uu tien.
 * Vao : anar (reg 4), anlpar (reg 5).
 * Ra  : ma che do ca hai cung chon: lay anar & anlpar, chi giu bit 5..8 (AN_TECH), roi chon
 *       cao nhat theo thu tu 100FD > 100HD > 10FD > 10HD. Khong co chung -> MODE_NONE.
 * Xem : l02_ex[1] (online: so voi code tham chieu tren ANAR/ANLPAR that). Khi DAT -> l02_expected.
 */
static uint32_t An_Resolve(uint16_t anar, uint16_t anlpar)
{
  /* TODO: viet code o day */
  (void)anar; (void)anlpar;
  return EX_UNIMPL_U32;
}

/*
 * Bai code 2.3 (co ban) - Doc toc do/duplex PHY dang chay tu PHYSCSR (reg 31 cua LAN8720A).
 * Vao : physcsr.
 * Ra  : giai ma truong Speed Indication [4:2]: 001 = 10HD, 101 = 10FD, 010 = 100HD, 110 = 100FD,
 *       gia tri khac -> MODE_NONE. Cac bit khac (vi du bit 12 autodone) khong anh huong.
 * Xem : l02_ex[2] (online: so voi tham chieu tren PHYSCSR that). Khi DAT -> l02_phy_mode.
 */
static uint32_t Physcsr_ToMode(uint16_t physcsr)
{
  /* TODO: viet code o day */
  (void)physcsr;
  return EX_UNIMPL_U32;
}

/*
 * Bai code 2.4 (trung binh) - MACCR phai bang bao nhieu de MAC khop voi PHY.
 * Vao : maccr = gia tri MACCR hien tai; mode = che do PHY (2..5).
 * Ra  : maccr voi bit FES (100M) va DM (full-duplex) dat/xoa theo mode, cac bit khac giu nguyen.
 *       mode khong phai 2..5 -> tra lai maccr nguyen ven.
 * Goi y: ETH_MACCR_FES, ETH_MACCR_DM trong stm32f407xx.h.
 * Xem : l02_ex[3] (online: dung ETH->MACCR that). Khi DAT -> l02_mac_matches_phy
 *       = (Mac_ExpectedMaccr(ETH->MACCR, l02_phy_mode) == ETH->MACCR).
 */
static uint32_t Mac_ExpectedMaccr(uint32_t maccr, uint32_t mode)
{
  /* TODO: viet code o day */
  (void)maccr; (void)mode;
  return EX_UNIMPL_U32;
}

/*
 * Bai code 2.5 (trung binh) - Phat hien su kien link tu 2 lan doc BSR lien tiep (latched-low).
 * Vao : read1 = lan doc BSR thu nhat (gia tri chot), read2 = lan doc thu hai (hien tai),
 *       prevUp = 1 neu truoc do ta coi link dang len, 0 neu dang xuong.
 * Ra  : chi xet bit 2 (BSR_LINK):
 *       prevUp = 1: read2 xuong -> LINK_EV_DOWN; read2 len nhung read1 xuong -> LINK_EV_FLAP
 *                   (rot ngan roi len lai); ca hai len -> LINK_EV_NONE.
 *       prevUp = 0: read2 len -> LINK_EV_UP; nguoc lai -> LINK_EV_NONE.
 * Xem : l02_ex[4]. Khi DAT, cac bo dem l02_link_down_cnt / l02_link_up_cnt / l02_flap_cnt dung ham nay.
 */
static uint32_t Bsr_LinkEvent(uint16_t read1, uint16_t read2, uint8_t prevUp)
{
  /* TODO: viet code o day */
  (void)read1; (void)read2; (void)prevUp;
  return EX_UNIMPL_U32;
}

/*
 * Bai code 2.6 (nang cao) - Bo phat hien duplex mismatch.
 * Vao : bcr (reg 0), aner (reg 6), mode (che do PHY 1..5), rxErrDelta = so loi CRC + alignment
 *       MAC dem them duoc ke tu lan kiem tra truoc (bo dem MMC).
 * Ra  : 0 neu mode khong phai 2..5 (khong co link). Nguoc lai, "nguy co" khi co MOT trong 3 dieu kien:
 *         (a) AN tat (BCR bit 12 = 0) va mode la full-duplex (doi phuong se parallel detect ra half)
 *         (b) AN bat nhung ANER bit 0 = 0 (doi phuong khong chay AN, ta da phai parallel detect)
 *         (c) ANER bit 4 = 1 (parallel detection fault)
 *       Khong co nguy co -> 0. Co nguy co: rxErrDelta > 0 -> 2, con lai -> 1.
 * Xem : l02_ex[5] (online: dung BCR/ANER/MMC that). Khi DAT -> l02_duplex_warn. Thu voi l02_cmd = 4.
 */
static uint32_t Duplex_Check(uint16_t bcr, uint16_t aner, uint32_t mode, uint32_t rxErrDelta)
{
  /* TODO: viet code o day */
  (void)bcr; (void)aner; (void)mode; (void)rxErrDelta;
  return EX_UNIMPL_U32;
}

/* ================================================================== */

static uint32_t s_tickFast = 0, s_tickSlow = 0;
static uint32_t s_tStart = 0;      /* moc bat dau do thoi gian AN, 0 = khong do */
static uint8_t  s_linkUp = 0;
static uint32_t s_prevRxErr = 0;   /* tong loi CRC + align lan doc truoc (bai code 2.6) */

static uint32_t BestCommonMode(uint16_t common)
{
  /* Bang uu tien IEEE 802.3 Annex 28B: 100FD > 100T4 > 100HD > 10FD > 10HD */
  if (common & AN_100FD) return MODE_100FD;
  if (common & AN_100HD) return MODE_100HD;
  if (common & AN_10FD)  return MODE_10FD;
  if (common & AN_10HD)  return MODE_10HD;
  return MODE_NONE;
}

static uint32_t PhyModeFromPhyscsr(uint16_t v)
{
  switch ((v >> 2) & 0x7U)   /* Speed Indication [4:2] cua LAN8720A */
  {
    case 1: return MODE_10HD;
    case 5: return MODE_10FD;
    case 2: return MODE_100HD;
    case 6: return MODE_100FD;
    default: return MODE_NONE;
  }
}

static uint32_t MacMode(void)
{
  uint32_t cr = ETH->MACCR;
  uint8_t fast = (cr & ETH_MACCR_FES) ? 1U : 0U;
  uint8_t full = (cr & ETH_MACCR_DM) ? 1U : 0U;
  if (fast) return full ? MODE_100FD : MODE_100HD;
  return full ? MODE_10FD : MODE_10HD;
}

/* ============ KHU VUC CHAM BAI (khong can sua) ==================== */

enum { EX_ANAR = 0, EX_RESOLVE, EX_PHYSCSR, EX_MACCR, EX_LINKEV, EX_DUPLEX, EX_COUNT };

static uint8_t s_offTodo[EX_COUNT];
static uint8_t s_offOk[EX_COUNT];

/* --- Code tham chieu --- */
static uint32_t Ref_AnarBuild(uint32_t maxSpeed, uint8_t fullDuplex, uint8_t pause)
{
  uint32_t v = 0x0001U;                         /* selector IEEE 802.3 */
  if (maxSpeed != 10U && maxSpeed != 100U) return 0x0001U;
  v |= AN_10HD | (fullDuplex ? AN_10FD : 0U);
  if (maxSpeed == 100U) v |= AN_100HD | (fullDuplex ? AN_100FD : 0U);
  if (pause) v |= (1U << 10);
  return v;
}

static uint32_t Ref_Resolve(uint16_t anar, uint16_t anlpar)
{
  return BestCommonMode((uint16_t)(anar & anlpar & AN_TECH));
}

static uint32_t Ref_MacExpected(uint32_t maccr, uint32_t mode)
{
  if (mode < MODE_100FD || mode > MODE_10HD) return maccr;
  maccr &= ~(ETH_MACCR_FES | ETH_MACCR_DM);
  if (mode == MODE_100FD || mode == MODE_100HD) maccr |= ETH_MACCR_FES;
  if (mode == MODE_100FD || mode == MODE_10FD)  maccr |= ETH_MACCR_DM;
  return maccr;
}

static uint32_t Ref_LinkEvent(uint16_t read1, uint16_t read2, uint8_t prevUp)
{
  if (prevUp)
  {
    if (!(read2 & BSR_LINK)) return LINK_EV_DOWN;
    if (!(read1 & BSR_LINK)) return LINK_EV_FLAP;
    return LINK_EV_NONE;
  }
  return (read2 & BSR_LINK) ? LINK_EV_UP : LINK_EV_NONE;
}

static uint32_t Ref_Duplex(uint16_t bcr, uint16_t aner, uint32_t mode, uint32_t rxErrDelta)
{
  uint8_t fd, an, risk;
  if (mode < MODE_100FD || mode > MODE_10HD) return 0U;
  fd   = (mode == MODE_100FD || mode == MODE_10FD) ? 1U : 0U;
  an   = (bcr & BCR_AN_EN) ? 1U : 0U;
  risk = (uint8_t)((!an && fd) || (an && !(aner & 0x0001U)) || (aner & 0x0010U));
  if (!risk) return 0U;
  return (rxErrDelta > 0U) ? 2U : 1U;
}

/* --- Test vector offline (dap an da kiem chung bang script Python) --- */
static const struct { uint32_t sp; uint8_t fd, pause; uint32_t exp; } kAnarVec[] = {
  { 100U, 1U, 0U, 0x01E1U }, {  10U, 1U, 0U, 0x0061U }, { 100U, 0U, 0U, 0x00A1U },
  {  10U, 0U, 0U, 0x0021U }, { 100U, 1U, 1U, 0x05E1U }, {  10U, 0U, 1U, 0x0421U },
  {1000U, 1U, 0U, 0x0001U }, {   0U, 1U, 1U, 0x0001U }, { 100U, 2U, 0U, 0x01E1U },
};

static const struct { uint16_t anar, anlpar; uint32_t exp; } kResolveVec[] = {
  { 0x01E1U, 0x45E1U, MODE_100FD }, { 0x01E1U, 0x4061U, MODE_10FD },  { 0x0061U, 0x45E1U, MODE_10FD },
  { 0x0181U, 0x40A1U, MODE_100HD }, { 0x0021U, 0x01E1U, MODE_10HD },  { 0x0181U, 0x4061U, MODE_NONE },
  { 0x01E1U, 0x0000U, MODE_NONE },  { 0x05E1U, 0x0401U, MODE_NONE },  { 0xFFFFU, 0xFFFFU, MODE_100FD },
  { 0x0141U, 0x41C1U, MODE_100FD }, { 0x00C1U, 0x0141U, MODE_10FD },  { 0x00E1U, 0x40E1U, MODE_100HD },
};

static const struct { uint16_t v; uint32_t exp; } kPhyscsrVec[] = {
  { 0x1058U, MODE_100FD }, { 0x1048U, MODE_100HD }, { 0x1054U, MODE_10FD }, { 0x1044U, MODE_10HD },
  { 0x0040U, MODE_NONE },  { 0x005CU, MODE_NONE },  { 0x004CU, MODE_NONE }, { 0x0050U, MODE_NONE },
  { 0xFFFFU, MODE_NONE },  { 0x0018U, MODE_100FD },
};

static const struct { uint32_t maccr, mode, exp; } kMacVec[] = {
  { 0x0000880CU, MODE_100FD, 0x0000C80CU }, { 0x0000C80CU, MODE_10HD,  0x0000800CU },
  { 0x0000C80CU, MODE_100HD, 0x0000C00CU }, { 0x00000000U, MODE_10FD,  0x00000800U },
  { 0xFFFFFFFFU, MODE_10HD,  0xFFFFB7FFU }, { 0x12345678U, MODE_NONE,  0x12345678U },
  { 0x12345678U, 7U,         0x12345678U }, { 0x00004000U, MODE_100FD, 0x00004800U },
  { 0x0000C00CU, MODE_10FD,  0x0000880CU },
};

static const struct { uint16_t r1, r2; uint8_t prev; uint32_t exp; } kLinkVec[] = {
  { 0x782DU, 0x782DU, 1U, LINK_EV_NONE }, { 0x7809U, 0x7809U, 1U, LINK_EV_DOWN },
  { 0x7809U, 0x782DU, 1U, LINK_EV_FLAP }, { 0x782DU, 0x7809U, 1U, LINK_EV_DOWN },
  { 0x7809U, 0x782DU, 0U, LINK_EV_UP },   { 0x782DU, 0x782DU, 0U, LINK_EV_UP },
  { 0x7809U, 0x7809U, 0U, LINK_EV_NONE }, { 0x782DU, 0x7809U, 0U, LINK_EV_NONE },
  { 0x0004U, 0x0004U, 1U, LINK_EV_NONE }, { 0xFFFBU, 0xFFFBU, 1U, LINK_EV_DOWN },
};

static const struct { uint16_t bcr, aner; uint32_t mode, err, exp; } kDuplexVec[] = {
  { 0x3100U, 0x0001U, MODE_100FD,  0U, 0U },   /* binh thuong: hai ben cung AN */
  { 0x3100U, 0x0001U, MODE_100FD, 50U, 0U },   /* co loi nhung cau hinh dung: loi do cap, khong phai mismatch */
  { 0x2100U, 0x0000U, MODE_100FD,  0U, 1U },   /* l02_cmd = 4: ep 100FD */
  { 0x2100U, 0x0000U, MODE_100FD,  7U, 2U },
  { 0x2000U, 0x0000U, MODE_100HD,  9U, 0U },   /* ep 100HD: doi phuong parallel detect cung ra half */
  { 0x3100U, 0x0000U, MODE_100HD,  0U, 1U },   /* doi phuong khong chay AN */
  { 0x3100U, 0x0000U, MODE_100HD,  3U, 2U },
  { 0x3100U, 0x0011U, MODE_100FD,  0U, 1U },   /* parallel detection fault */
  { 0x2100U, 0x0000U, MODE_NONE,  99U, 0U },   /* khong co link */
  { 0x0100U, 0x0000U, MODE_10FD,   1U, 2U },
  { 0x0000U, 0x0000U, MODE_10HD,   1U, 0U },
  { 0x3100U, 0x0001U, 6U,          5U, 0U },
  { 0x3100U, 0x0001U, MODE_10FD,   0U, 0U },
};

#define NVEC(a) (sizeof(a) / sizeof((a)[0]))

/* Ghi ket qua mot vector: r la ket qua cua nguoi hoc, e la dap an */
static void Tally(uint32_t r, uint32_t e, uint8_t *todo, uint8_t *ok)
{
  if (r == EX_UNIMPL_U32) *todo = 1U;
  else if (r != e)        *ok = 0U;
}

static void RunOffline(void)
{
  uint8_t t, o;
  uint32_t i;

  t = 0U; o = 1U;
  for (i = 0; i < NVEC(kAnarVec); i++)
    Tally(Anar_Build(kAnarVec[i].sp, kAnarVec[i].fd, kAnarVec[i].pause), kAnarVec[i].exp, &t, &o);
  s_offTodo[EX_ANAR] = t; s_offOk[EX_ANAR] = o;

  t = 0U; o = 1U;
  for (i = 0; i < NVEC(kResolveVec); i++)
    Tally(An_Resolve(kResolveVec[i].anar, kResolveVec[i].anlpar), kResolveVec[i].exp, &t, &o);
  s_offTodo[EX_RESOLVE] = t; s_offOk[EX_RESOLVE] = o;

  t = 0U; o = 1U;
  for (i = 0; i < NVEC(kPhyscsrVec); i++)
    Tally(Physcsr_ToMode(kPhyscsrVec[i].v), kPhyscsrVec[i].exp, &t, &o);
  s_offTodo[EX_PHYSCSR] = t; s_offOk[EX_PHYSCSR] = o;

  t = 0U; o = 1U;
  for (i = 0; i < NVEC(kMacVec); i++)
    Tally(Mac_ExpectedMaccr(kMacVec[i].maccr, kMacVec[i].mode), kMacVec[i].exp, &t, &o);
  s_offTodo[EX_MACCR] = t; s_offOk[EX_MACCR] = o;

  t = 0U; o = 1U;
  for (i = 0; i < NVEC(kLinkVec); i++)
    Tally(Bsr_LinkEvent(kLinkVec[i].r1, kLinkVec[i].r2, kLinkVec[i].prev), kLinkVec[i].exp, &t, &o);
  s_offTodo[EX_LINKEV] = t; s_offOk[EX_LINKEV] = o;

  t = 0U; o = 1U;
  for (i = 0; i < NVEC(kDuplexVec); i++)
    Tally(Duplex_Check(kDuplexVec[i].bcr, kDuplexVec[i].aner, kDuplexVec[i].mode, kDuplexVec[i].err),
          kDuplexVec[i].exp, &t, &o);
  s_offTodo[EX_DUPLEX] = t; s_offOk[EX_DUPLEX] = o;

  for (i = 0; i < EX_COUNT; i++) Ex_Set(&l02_ex[i], s_offTodo[i], s_offOk[i]);
  l02_ex_done = Ex_CountPass(l02_ex, EX_COUNT);
}

/* Online: so ham cua nguoi hoc (r) voi tham chieu (e) tren du lieu that */
static void OnlineSet(uint32_t idx, uint32_t r, uint32_t e)
{
  if (s_offTodo[idx]) return;                       /* van con TODO: giu nguyen */
  Ex_Set(&l02_ex[idx], r == EX_UNIMPL_U32, s_offOk[idx] && (r == e));
}

static int Passed(uint32_t idx)
{
  return l02_ex[idx] == EX_PASS;
}

/* ================================================================== */

static void Wr(uint8_t reg, uint16_t v)
{
  if (Phy_Write(reg, v) != 0) l02_last_err = -1;
}

static void RestartAn(void)
{
  Wr(PHYREG_BCR, BCR_AN_EN | BCR_AN_RESTART);
  s_tStart = HAL_GetTick();
}

/* ANAR cho lenh 1 va 3: dung Anar_Build cua ban khi da DAT (gia tri giong het hang so cu) */
static uint16_t AnarFor(uint32_t maxSpeed)
{
  uint32_t v = Passed(EX_ANAR) ? Anar_Build(maxSpeed, 1U, 0U) : Ref_AnarBuild(maxSpeed, 1U, 0U);
  return (uint16_t)v;
}

static void HandleCommand(void)
{
  switch (l02_cmd)
  {
    case 1: Wr(PHYREG_ANAR, AnarFor(10U)); RestartAn(); break;    /* 0x0061 */
    case 2: Wr(PHYREG_ANAR, 0x0181U); RestartAn(); break;
    case 3: Wr(PHYREG_ANAR, AnarFor(100U)); RestartAn(); break;   /* 0x01E1 */
    case 4: Wr(PHYREG_BCR, BCR_SPEED100 | BCR_FULLDUPLEX); s_tStart = HAL_GetTick(); break;
    case 5: Wr(PHYREG_BCR, BCR_SPEED100); s_tStart = HAL_GetTick(); break;
    case 6: RestartAn(); break;
    case 99: RunOffline(); break;
    default: break;
  }
  l02_cmd = 0;
}

void L02_Init(void)
{
  s_tickFast = s_tickSlow = HAL_GetTick();
  s_prevRxErr = ETH->MMCRFCECR + ETH->MMCRFAECR;
  RunOffline();
}

void L02_MainFunction(void)
{
  uint16_t r1 = 0, r2 = 0;

  if (l02_cmd != 0U) HandleCommand();

  /* Moi 20 ms: theo doi link. Doc BSR 2 lan: lan dau la gia tri chot (bat duoc lan rot ngan),
     lan hai la trang thai hien tai. Luu y: lwIP cung doc BSR moi 100 ms nen co the xoa chot truoc. */
  if (HAL_GetTick() - s_tickFast >= 20U)
  {
    s_tickFast = HAL_GetTick();
    if (Phy_Read(PHYREG_BSR, &r1) == 0 && Phy_Read(PHYREG_BSR, &r2) == 0)
    {
      uint32_t ev;
      l02_bsr = r2;
      /* Bai code 2.5: dung ham cua ban khi da DAT */
      ev = Passed(EX_LINKEV) ? Bsr_LinkEvent(r1, r2, s_linkUp) : Ref_LinkEvent(r1, r2, s_linkUp);
      if (ev == LINK_EV_DOWN || ev == LINK_EV_FLAP)
      {
        l02_link_down_cnt++;
        s_tStart = HAL_GetTick();          /* do thoi gian tu luc mat link toi luc co lai */
      }
      if (ev == LINK_EV_DOWN) s_linkUp = 0;
      if (ev == LINK_EV_UP || ev == LINK_EV_FLAP)
      {
        s_linkUp = 1;
        l02_link_up_cnt++;
      }
      if (ev == LINK_EV_FLAP) l02_flap_cnt++;
      /* AN xong (hoac dang ep toc do) va link len: dung dong ho */
      if (s_tStart != 0U && (r2 & BSR_LINK))
      {
        l02_an_time_ms = HAL_GetTick() - s_tStart;
        s_tStart = 0;
      }
    }
  }

  /* Moi 500 ms: doc cac thanh ghi AN va giai ma */
  if (HAL_GetTick() - s_tickSlow >= 500U)
  {
    uint16_t v = 0;
    uint32_t ref, mine, maccr, rxErr, rxDelta;
    s_tickSlow = HAL_GetTick();
    if (Phy_Read(PHYREG_BCR, &v) == 0)     l02_bcr = v;
    if (Phy_Read(PHYREG_ANAR, &v) == 0)    l02_anar = v;
    if (Phy_Read(PHYREG_ANLPAR, &v) == 0)  l02_anlpar = v;
    if (Phy_Read(PHYREG_ANER, &v) == 0)    l02_aner = v;
    if (Phy_Read(PHYREG_PHYSCSR, &v) == 0) l02_physcsr = v;

    l02_common          = (uint16_t)(l02_anar & l02_anlpar & AN_TECH);
    l02_partner_an_able = (l02_aner & 0x0001U) ? 1U : 0U;
    l02_parallel_fault  = (l02_aner & 0x0010U) ? 1U : 0U;

    /* Bai code 2.2: ket qua theo bang uu tien */
    ref = Ref_Resolve(l02_anar, l02_anlpar);
    if (!s_offTodo[EX_RESOLVE])
    {
      mine = An_Resolve(l02_anar, l02_anlpar);
      OnlineSet(EX_RESOLVE, mine, ref);
      if (Passed(EX_RESOLVE)) ref = mine;
    }
    l02_expected = ref;

    /* Bai code 2.3: PHY dang chay che do nao */
    ref = PhyModeFromPhyscsr(l02_physcsr);
    if (!s_offTodo[EX_PHYSCSR])
    {
      mine = Physcsr_ToMode(l02_physcsr);
      OnlineSet(EX_PHYSCSR, mine, ref);
      if (Passed(EX_PHYSCSR)) ref = mine;
    }
    l02_phy_mode = s_linkUp ? ref : MODE_NONE;

    /* Bai code 2.4: MAC co khop voi PHY khong */
    l02_mac_mode = MacMode();
    maccr = ETH->MACCR;
    ref = Ref_MacExpected(maccr, l02_phy_mode);
    if (!s_offTodo[EX_MACCR] && s_linkUp && l02_phy_mode != MODE_NONE)
    {
      mine = Mac_ExpectedMaccr(maccr, l02_phy_mode);
      OnlineSet(EX_MACCR, mine, ref);
      if (Passed(EX_MACCR)) ref = mine;
    }
    l02_mac_matches_phy = (s_linkUp && l02_phy_mode != MODE_NONE && ref == maccr) ? 1U : 0U;

    /* Bo dem MMC cua MAC: mac dinh khong tu xoa khi doc */
    l02_rx_crc_err   = ETH->MMCRFCECR;
    l02_rx_align_err = ETH->MMCRFAECR;
    l02_tx_collision = ETH->MMCTGFSCCR + ETH->MMCTGFMSCCR;

    /* Bai code 2.6: phat hien duplex mismatch */
    rxErr   = l02_rx_crc_err + l02_rx_align_err;
    rxDelta = rxErr - s_prevRxErr;
    s_prevRxErr = rxErr;
    ref = Ref_Duplex(l02_bcr, l02_aner, l02_phy_mode, rxDelta);
    if (!s_offTodo[EX_DUPLEX])
    {
      mine = Duplex_Check(l02_bcr, l02_aner, l02_phy_mode, rxDelta);
      OnlineSet(EX_DUPLEX, mine, ref);
      if (Passed(EX_DUPLEX)) ref = mine;
    }
    l02_duplex_warn = ref;

    l02_ex_done = Ex_CountPass(l02_ex, EX_COUNT);
  }
}
