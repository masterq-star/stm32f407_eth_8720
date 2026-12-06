/*
 * l01_mdio.c - Bai 01: tu doc/ghi thanh ghi PHY qua MDIO, khong dung HAL.
 * Ly thuyet va loi giai: docs/lesson01-mac-phy-mdio.html, muc 8 (bai tap code) va muc 9.
 *
 * Cach dung (Live Expressions trong CubeIDE):
 *   l01_id1, l01_id2  : ID doc bang Mii_Read cua ban; phai bang 0x0007 / 0xC0F1
 *   l01_mdio_ok       : 1 = khop voi dbg_phy_id1/2 (doc bang HAL)
 *   l01_regs[32]      : dump 32 thanh ghi, cap nhat moi giay (xem dang Hex)
 *   l01_cmd           : ghi so vao day de ra lenh (tu ve 0 khi xong):
 *        1 = bat dau thi nghiem latched-low: tam dung moi thu doc PHY o nen
 *            -> rut cap ~1 s roi cam lai -> ghi 2
 *        2 = doc BSR hai lan lien tiep vao l01_bsr_read1 / l01_bsr_read2, roi chay lai binh thuong
 *        3 = ep 10 Mbps full-duplex (ghi BCR = 0x0100)
 *        4 = bat lai auto-negotiation (ghi BCR = 0x3300)
 *       99 = cham lai toan bo bai tap code (offline + online)
 *
 * Bai tap code (khu vuc "BAI TAP CODE" ngay ben duoi), ket qua cham:
 *   l01_ex[0..5]      : 0 chua chay, 1 DAT, 2 SAI, 3 con TODO
 *   l01_ex_done       : so bai DAT (toi da 6)
 *     [0] Mii_BuildAddr   (offline)          [3] Bsr_Decode         (offline + online)
 *     [1] Mdc_ClockRange  (offline + online) [4] Mii_Read/Mii_Write (online, bai 1.1 cu)
 *     [2] PhyId_Decode    (offline + online) [5] Mdio_Scan          (online, nang cao)
 *   Ket qua dung ham cua ban (khi DAT; con TODO thi dung code tham chieu):
 *   l01_miiar_example : gia tri MACMIIAR de doc reg 2 cua PHY (bai code 1.1)
 *   l01_cr_bits, l01_mdc_khz          : truong CR va tan so MDC (bai code 1.2)
 *   l01_phy_oui, l01_phy_model, l01_phy_rev   : giai ma ID (bai code 1.3)
 *   l01_bsr_link, l01_bsr_an_done, l01_bsr_caps : giai ma dbg_bsr (bai code 1.4)
 *   l01_mdio_wr_ok    : 1 = Mii_Write cua ban ghi dung (bai code 1.5)
 *   l01_scan_mask, l01_scan_first : ket qua quet MDIO 0..31 (bai code 1.6)
 */
#include "l01_mdio.h"
#include "app_main.h"
#include "eth_diag.h"
#include "exercise.h"
#include "phy.h"
#include "main.h"

#define MII_TIMEOUT_MS  5U

#define PHY_REG_BCR     0U
#define PHY_REG_BSR     1U
#define PHY_REG_PHYID1  2U
#define PHY_REG_PHYID2  3U
#define PHY_REG_ANAR    4U

/* Ket qua giai ma thanh ghi ID (bai code 1.3) */
typedef struct
{
  uint32_t oui;     /* 22 bit: ID1[15:0] ghep voi ID2[15:10] */
  uint8_t  model;   /* ID2[9:4] */
  uint8_t  rev;     /* ID2[3:0] */
} PhyIdInfo_t;

/* Ket qua giai ma BSR (bai code 1.4). Moi truong la 0 hoac 1, rieng caps la 4 bit */
typedef struct
{
  uint8_t link;          /* bit 2 */
  uint8_t an_done;       /* bit 5: auto-negotiation complete */
  uint8_t an_able;       /* bit 3: PHY co kha nang auto-negotiation */
  uint8_t remote_fault;  /* bit 4 */
  uint8_t caps;          /* bit0 = 10HD, bit1 = 10FD, bit2 = 100HD, bit3 = 100FD (lay tu BSR[14:11]) */
} BsrInfo_t;

volatile uint16_t l01_id1       = 0;
volatile uint16_t l01_id2       = 0;
volatile uint32_t l01_mdio_ok   = 0;
volatile uint16_t l01_regs[32]  = {0};
volatile uint32_t l01_cmd       = 0;
volatile uint16_t l01_bsr_read1 = 0;
volatile uint16_t l01_bsr_read2 = 0;
volatile int32_t  l01_last_err  = 0;   /* -1 = Mii_Read/Mii_Write bi timeout */

/* Bai tap code */
volatile uint8_t  l01_ex[EX_MAX];
volatile uint8_t  l01_ex_done       = 0;
volatile uint32_t l01_miiar_example = 0;
volatile uint32_t l01_cr_bits       = 0;
volatile uint32_t l01_mdc_khz       = 0;
volatile uint32_t l01_phy_oui       = 0;
volatile uint32_t l01_phy_model     = 0;
volatile uint32_t l01_phy_rev       = 0;
volatile uint32_t l01_bsr_link      = 0;
volatile uint32_t l01_bsr_an_done   = 0;
volatile uint32_t l01_bsr_caps      = 0;
volatile uint32_t l01_mdio_wr_ok    = 0;
volatile uint32_t l01_scan_mask     = 0;
volatile uint32_t l01_scan_first    = 0xFF;

static uint8_t  s_phy  = 1U;
static uint32_t s_tick = 0;
static uint8_t  s_latchArmed = 0U;   /* 1 = dang cho rut/cam cap, khong duoc doc BSR */

/* ===================== BAI TAP CODE ===================== */
/*
 * Moi ham duoi day dang tra ve gia tri "chua lam" (EX_UNIMPL_*). Xoa dong do va viet code
 * cua ban. Nap lai roi xem l01_ex[] trong Live Expressions (hoac ghi l01_cmd = 99 de cham lai).
 */

/*
 * Bai code 1.1 (co ban) - Ghep gia tri MACMIIAR.
 * Vao : phyAddr (0..31), reg (0..31), write (0 = doc, khac 0 = ghi), cr = truong CR [4:2]
 *       da o dung vi tri (vi du ETH_MACMIIAR_CR_Div102 = 0x10).
 * Ra  : gia tri 32 bit de ghi vao ETH->MACMIIAR: PA [15:11], MR [10:6], CR [4:2], MW [1], MB [0] = 1.
 *       Gia tri vuot pham vi phai bi cat bang mat na (giong HAL), vi du phyAddr = 33 thanh 1.
 * Goi y: ETH_MACMIIAR_PA, ETH_MACMIIAR_MR, ETH_MACMIIAR_CR, ETH_MACMIIAR_MW, ETH_MACMIIAR_MB.
 * Xem : l01_ex[0]; l01_miiar_example = Mii_BuildAddr(PHY, 2, 0, CR hien tai), vi du 0x0891.
 */
static uint32_t Mii_BuildAddr(uint8_t phyAddr, uint8_t reg, uint8_t write, uint32_t cr)
{
  /* TODO: viet code o day */
  (void)phyAddr; (void)reg; (void)write; (void)cr;
  return EX_UNIMPL_U32;
}

/*
 * Bai code 1.2 (co ban) - Chon bo chia MDC theo HCLK.
 * Vao : hclkHz, tan so HCLK tinh bang Hz (vi du 168000000).
 * Ra  : truong CR da dat dung vi tri, theo bang cua HAL_ETH_SetMDIOClockRange():
 *         hclk < 35 MHz  -> ETH_MACMIIAR_CR_Div16    hclk < 60 MHz  -> ETH_MACMIIAR_CR_Div26
 *         hclk < 100 MHz -> ETH_MACMIIAR_CR_Div42    hclk < 150 MHz -> ETH_MACMIIAR_CR_Div62
 *         con lai        -> ETH_MACMIIAR_CR_Div102
 *       Muc tieu: MDC <= 2.5 MHz (chuan IEEE 802.3).
 * Xem : l01_ex[1] (online: so voi CR dang nam trong ETH->MACMIIAR); l01_cr_bits, l01_mdc_khz.
 */
static uint32_t Mdc_ClockRange(uint32_t hclkHz)
{
  /* TODO: viet code o day */
  (void)hclkHz;
  return EX_UNIMPL_U32;
}

/*
 * Bai code 1.3 (co ban) - Giai ma PHY Identifier (reg 2 va reg 3).
 * Vao : id1 = reg 2, id2 = reg 3.
 * Ra  : out->oui   = 22 bit OUI: (id1 << 6) | (id2 >> 10)
 *       out->model = id2 [9:4]  (LAN8720A: 0x0F)
 *       out->rev   = id2 [3:0]
 *       return 0 khi xong.
 * Xem : l01_ex[2] (online: giai ma dbg_phy_id1/2 doc bang HAL); l01_phy_oui/model/rev.
 */
static int PhyId_Decode(uint16_t id1, uint16_t id2, PhyIdInfo_t *out)
{
  /* TODO: viet code o day, nho return 0 */
  (void)id1; (void)id2; (void)out;
  return EX_UNIMPL_I32;
}

/*
 * Bai code 1.4 (trung binh) - Giai ma Basic Status Register (reg 1).
 * Vao : bsr = gia tri reg 1.
 * Ra  : dien day du *out (xem BsrInfo_t o tren), return 0 khi xong.
 *       link = bit 2, an_able = bit 3, remote_fault = bit 4, an_done = bit 5,
 *       caps = 4 bit lay tu bit 11 (10HD), 12 (10FD), 13 (100HD), 14 (100FD).
 * Xem : l01_ex[3] (online: giai ma dbg_bsr); l01_bsr_link, l01_bsr_an_done, l01_bsr_caps.
 */
static int Bsr_Decode(uint16_t bsr, BsrInfo_t *out)
{
  /* TODO: viet code o day, nho return 0 */
  (void)bsr; (void)out;
  return EX_UNIMPL_I32;
}

/*
 * Bai code 1.5 (trung binh) = BAI 1.1 cu: viet 2 ham Mii_Read / Mii_Write.
 * Bo cham (online): doc reg 2, 3, 4 bang ham cua ban va so voi HAL; ghi thu ANAR
 * (dao bit 5) bang Mii_Write roi doc lai bang HAL, sau do tra ANAR ve nhu cu.
 * Xem : l01_ex[4], l01_mdio_ok (doc dung), l01_mdio_wr_ok (ghi dung).
 */

/* Tuong duong Eth_ReadMii() trong AUTOSAR */
static int Mii_Read(uint8_t phyAddr, uint8_t reg, uint16_t *val)
{
  uint32_t tmp = ETH->MACMIIAR & ETH_MACMIIAR_CR;   /* giu nguyen bo chia MDC */
  /* TODO: OR dia chi PHY vao bit [15:11], so thanh ghi vao bit [10:6] */
  /* TODO: MW = 0 (doc), dat MB = 1 de bat dau */
  ETH->MACMIIAR = tmp;
  /* TODO: cho MB ve 0; qua MII_TIMEOUT_MS thi return -1 */
  (void)phyAddr;
  (void)reg;
  *val = (uint16_t)ETH->MACMIIDR;
  return 0;
}

/* Tuong duong Eth_WriteMii() */
static int Mii_Write(uint8_t phyAddr, uint8_t reg, uint16_t val)
{
  /* TODO: ghi val vao MACMIIDR TRUOC, roi ghi MACMIIAR voi MW = 1, MB = 1, cho MB ve 0 */
  (void)phyAddr;
  (void)reg;
  (void)val;
  return 0;
}

/*
 * Bai code 1.6 (nang cao) - Quet bus MDIO tim PHY, dung Mii_Read cua ban.
 * Vao : khong co.
 * Ra  : mat na 32 bit, bit n = 1 neu o dia chi n co PHY tra loi. Doc reg 2 (ID1) o tung dia chi
 *       0..31; coi la "co PHY" khi Mii_Read tra 0 va ID1 khac 0xFFFF va khac 0x0000
 *       (khong ai tra loi thi MDIO duoc dien tro keo len, doc ra 0xFFFF).
 * Chi cham khi bai 1.5 phan doc da dung. Doc ID1 khong co tac dung phu, nen khong lam phien lwIP.
 * Xem : l01_ex[5]; l01_scan_mask (mong doi bit 1 = 1), l01_scan_first (dia chi PHY dau tien).
 */
static uint32_t Mdio_Scan(void)
{
  /* TODO: viet code o day */
  return EX_UNIMPL_U32;
}

/* ================================================================== */
/* ============ KHU VUC CHAM BAI (khong can sua) ==================== */

extern ETH_HandleTypeDef heth;

enum { EX_BUILD = 0, EX_CR, EX_ID, EX_BSR, EX_MII, EX_SCAN, EX_COUNT };

/* Ket qua phan offline cua tung bai, de phan online gop vao */
static uint8_t  s_offTodo[EX_COUNT];
static uint8_t  s_offOk[EX_COUNT];
static uint8_t  s_onlineDone = 0U;
static uint32_t s_tInit = 0;

/* --- Code tham chieu --- */
static uint32_t Ref_BuildAddr(uint8_t phyAddr, uint8_t reg, uint8_t write, uint32_t cr)
{
  uint32_t v = (((uint32_t)phyAddr << 11) & ETH_MACMIIAR_PA) | (((uint32_t)reg << 6) & ETH_MACMIIAR_MR) |
               (cr & ETH_MACMIIAR_CR) | ETH_MACMIIAR_MB;
  if (write != 0U) v |= ETH_MACMIIAR_MW;
  return v;
}

static uint32_t Ref_ClockRange(uint32_t hclk)
{
  if (hclk < 35000000U)  return ETH_MACMIIAR_CR_Div16;
  if (hclk < 60000000U)  return ETH_MACMIIAR_CR_Div26;
  if (hclk < 100000000U) return ETH_MACMIIAR_CR_Div42;
  if (hclk < 150000000U) return ETH_MACMIIAR_CR_Div62;
  return ETH_MACMIIAR_CR_Div102;
}

static uint32_t CrDivider(uint32_t cr)
{
  switch (cr & ETH_MACMIIAR_CR)
  {
    case ETH_MACMIIAR_CR_Div16:  return 16U;
    case ETH_MACMIIAR_CR_Div26:  return 26U;
    case ETH_MACMIIAR_CR_Div42:  return 42U;
    case ETH_MACMIIAR_CR_Div62:  return 62U;
    case ETH_MACMIIAR_CR_Div102: return 102U;
    default:                     return 0U;
  }
}

static void Ref_PhyId(uint16_t id1, uint16_t id2, PhyIdInfo_t *o)
{
  o->oui   = (((uint32_t)id1 << 6) | ((uint32_t)id2 >> 10)) & 0x3FFFFFU;
  o->model = (uint8_t)((id2 >> 4) & 0x3FU);
  o->rev   = (uint8_t)(id2 & 0x0FU);
}

static void Ref_Bsr(uint16_t v, BsrInfo_t *o)
{
  o->link         = (uint8_t)((v >> 2) & 1U);
  o->an_able      = (uint8_t)((v >> 3) & 1U);
  o->remote_fault = (uint8_t)((v >> 4) & 1U);
  o->an_done      = (uint8_t)((v >> 5) & 1U);
  o->caps         = (uint8_t)((v >> 11) & 0x0FU);
}

static int SameId(const PhyIdInfo_t *a, const PhyIdInfo_t *b)
{
  return (a->oui == b->oui) && (a->model == b->model) && (a->rev == b->rev);
}

static int SameBsr(const BsrInfo_t *a, const BsrInfo_t *b)
{
  return (a->link == b->link) && (a->an_done == b->an_done) && (a->an_able == b->an_able) &&
         (a->remote_fault == b->remote_fault) && (a->caps == b->caps);
}

/* --- Test vector offline (dap an da kiem chung bang script Python) --- */
static const struct { uint8_t p, r, w; uint32_t cr, exp; } kBuildVec[] = {
  {  1U,  2U, 0U, 0x10U, 0x0891U },   /* doc ID1 cua PHY 1, HCLK 168 MHz */
  {  1U,  0U, 1U, 0x10U, 0x0813U },   /* ghi BCR */
  { 31U, 31U, 1U, 0x1CU, 0xFFDFU },
  {  0U,  1U, 0U, 0x00U, 0x0041U },   /* Div42 = 0 */
  { 33U,  2U, 0U, 0x10U, 0x0891U },   /* phyAddr 33 bi cat thanh 1 */
  {  1U, 37U, 1U, 0x0CU, 0x094FU },   /* reg 37 bi cat thanh 5 */
  {  1U,  4U, 5U, 0xFFU, 0x091FU },   /* write = 5 van la ghi; cr co bit rac */
};

static const struct { uint32_t hclk, exp; } kCrVec[] = {
  {  25000000U, 0x08U }, {  34999999U, 0x08U }, {  35000000U, 0x0CU }, {  59999999U, 0x0CU },
  {  60000000U, 0x00U }, {  84000000U, 0x00U }, {  99999999U, 0x00U }, { 100000000U, 0x04U },
  { 149999999U, 0x04U }, { 150000000U, 0x10U }, { 168000000U, 0x10U },
};

static const struct { uint16_t id1, id2; uint32_t oui; uint8_t model, rev; } kIdVec[] = {
  { 0x0007U, 0xC0F1U, 0x0001F0U, 0x0FU, 1U },    /* LAN8720A */
  { 0x0007U, 0xC131U, 0x0001F0U, 0x13U, 1U },    /* LAN8742A */
  { 0x0022U, 0x1561U, 0x000885U, 0x16U, 1U },
  { 0x2000U, 0x5C90U, 0x080017U, 0x09U, 0U },
  { 0xFFFFU, 0xFFFFU, 0x3FFFFFU, 0x3FU, 15U },   /* khong co PHY: doc ra toan 1 */
  { 0x0000U, 0x0000U, 0x000000U, 0x00U, 0U },
};

static const struct { uint16_t bsr; uint8_t link, an_done, an_able, rf, caps; } kBsrVec[] = {
  { 0x782DU, 1U, 1U, 1U, 0U, 0x0FU },   /* LAN8720A: link len, AN xong */
  { 0x7809U, 0U, 0U, 1U, 0U, 0x0FU },   /* chua cam cap */
  { 0x7829U, 0U, 1U, 1U, 0U, 0x0FU },   /* AN xong nhung link vua rot (chot) */
  { 0x0004U, 1U, 0U, 0U, 0U, 0x00U },
  { 0xFFFFU, 1U, 1U, 1U, 1U, 0x0FU },
  { 0x0000U, 0U, 0U, 0U, 0U, 0x00U },
  { 0x5812U, 0U, 0U, 0U, 1U, 0x0BU },
};

#define NVEC(a) (sizeof(a) / sizeof((a)[0]))

static void OfflineBuild(void)
{
  uint8_t todo = 0U, ok = 1U;
  for (uint32_t i = 0; i < NVEC(kBuildVec); i++)
  {
    uint32_t r = Mii_BuildAddr(kBuildVec[i].p, kBuildVec[i].r, kBuildVec[i].w, kBuildVec[i].cr);
    if (r == EX_UNIMPL_U32) todo = 1U;
    else if (r != kBuildVec[i].exp) ok = 0U;
  }
  s_offTodo[EX_BUILD] = todo; s_offOk[EX_BUILD] = ok;
}

static void OfflineCr(void)
{
  uint8_t todo = 0U, ok = 1U;
  for (uint32_t i = 0; i < NVEC(kCrVec); i++)
  {
    uint32_t r = Mdc_ClockRange(kCrVec[i].hclk);
    if (r == EX_UNIMPL_U32) todo = 1U;
    else if (r != kCrVec[i].exp) ok = 0U;
  }
  s_offTodo[EX_CR] = todo; s_offOk[EX_CR] = ok;
}

static void OfflineId(void)
{
  uint8_t todo = 0U, ok = 1U;
  for (uint32_t i = 0; i < NVEC(kIdVec); i++)
  {
    PhyIdInfo_t o = { 0xFFFFFFFFU, 0xFFU, 0xFFU };
    PhyIdInfo_t e = { kIdVec[i].oui, kIdVec[i].model, kIdVec[i].rev };
    if (PhyId_Decode(kIdVec[i].id1, kIdVec[i].id2, &o) != 0) todo = 1U;
    else if (!SameId(&o, &e)) ok = 0U;
  }
  s_offTodo[EX_ID] = todo; s_offOk[EX_ID] = ok;
}

static void OfflineBsr(void)
{
  uint8_t todo = 0U, ok = 1U;
  for (uint32_t i = 0; i < NVEC(kBsrVec); i++)
  {
    BsrInfo_t o = { 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU };
    BsrInfo_t e = { kBsrVec[i].link, kBsrVec[i].an_done, kBsrVec[i].an_able, kBsrVec[i].rf, kBsrVec[i].caps };
    if (Bsr_Decode(kBsrVec[i].bsr, &o) != 0) todo = 1U;
    else if (!SameBsr(&o, &e)) ok = 0U;
  }
  s_offTodo[EX_BSR] = todo; s_offOk[EX_BSR] = ok;
}

static void UpdateDone(void)
{
  l01_ex_done = Ex_CountPass(l01_ex, EX_COUNT);
}

static void RunOffline(void)
{
  OfflineBuild();
  OfflineCr();
  OfflineId();
  OfflineBsr();
  for (uint32_t i = EX_BUILD; i <= EX_BSR; i++)
  {
    Ex_Set(&l01_ex[i], s_offTodo[i], s_offOk[i]);
  }
  l01_ex[EX_MII]  = EX_NOT_RUN;   /* hai bai nay can PHY that, cham trong MainFunction */
  l01_ex[EX_SCAN] = EX_NOT_RUN;
  UpdateDone();
}

/* Online, chay moi giay: CR that va BSR that. Cap nhat bien Live Expressions. */
static void OnlinePeriodic(void)
{
  uint32_t crReal = ETH->MACMIIAR & ETH_MACMIIAR_CR;
  uint32_t hclk   = HAL_RCC_GetHCLKFreq();
  uint32_t cr     = crReal;

  /* Bai 1.1: chi hien thi */
  l01_miiar_example = (l01_ex[EX_BUILD] == EX_PASS) ? Mii_BuildAddr(s_phy, PHY_REG_PHYID1, 0U, crReal)
                                                    : Ref_BuildAddr(s_phy, PHY_REG_PHYID1, 0U, crReal);

  /* Bai 1.2 */
  if (!s_offTodo[EX_CR])
  {
    uint32_t mine = Mdc_ClockRange(hclk);
    Ex_Set(&l01_ex[EX_CR], mine == EX_UNIMPL_U32, s_offOk[EX_CR] && (mine == Ref_ClockRange(hclk)));
    if (l01_ex[EX_CR] == EX_PASS) cr = mine;
  }
  l01_cr_bits = cr;
  l01_mdc_khz = (CrDivider(cr) != 0U) ? (hclk / CrDivider(cr) / 1000U) : 0U;

  /* Bai 1.3: giai ma ID do HAL doc luc khoi dong */
  if (dbg_phy_id1 != 0U)
  {
    PhyIdInfo_t ref, mine = { 0xFFFFFFFFU, 0xFFU, 0xFFU };
    Ref_PhyId((uint16_t)dbg_phy_id1, (uint16_t)dbg_phy_id2, &ref);
    if (!s_offTodo[EX_ID])
    {
      int rc = PhyId_Decode((uint16_t)dbg_phy_id1, (uint16_t)dbg_phy_id2, &mine);
      Ex_Set(&l01_ex[EX_ID], rc != 0, s_offOk[EX_ID] && SameId(&mine, &ref));
    }
    if (l01_ex[EX_ID] != EX_PASS) mine = ref;
    l01_phy_oui = mine.oui; l01_phy_model = mine.model; l01_phy_rev = mine.rev;
  }

  /* Bai 1.4: giai ma BSR ma EthDiag doc bang HAL (khong doc them BSR de khoi xoa chot) */
  {
    BsrInfo_t ref, mine = { 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU };
    Ref_Bsr((uint16_t)dbg_bsr, &ref);
    if (!s_offTodo[EX_BSR])
    {
      int rc = Bsr_Decode((uint16_t)dbg_bsr, &mine);
      Ex_Set(&l01_ex[EX_BSR], rc != 0, s_offOk[EX_BSR] && SameBsr(&mine, &ref));
    }
    if (l01_ex[EX_BSR] != EX_PASS) mine = ref;
    l01_bsr_link = mine.link; l01_bsr_an_done = mine.an_done; l01_bsr_caps = mine.caps;
  }
  UpdateDone();
}

/* Online, chay mot lan (va sau lenh 99): Mii_Read / Mii_Write / Mdio_Scan.
   Tra ve -1 neu HAL chua doc duoc PHY (se thu lai sau). */
static int OnlineOnce(void)
{
  static const uint8_t regs[3] = { PHY_REG_PHYID1, PHY_REG_PHYID2, PHY_REG_ANAR };
  uint8_t rdTodo = 0U, rdOk = 1U, wrTodo = 0U, wrOk = 0U;
  uint16_t orig = 0, bcr0 = 0, rb = 0, bcr1 = 0;

  /* --- Mii_Read: dat "dau vet" vao MACMIIDR; ham chua viet se tra lai dung dau vet do --- */
  for (uint32_t i = 0; i < 3U; i++)
  {
    uint16_t ref = 0, mine = 0;
    if (Phy_Read(regs[i], &ref) != 0) return -1;         /* HAL loi: de lan sau */
    ETH->MACMIIDR = EX_UNIMPL_U16;
    if (Mii_Read(s_phy, regs[i], &mine) != 0) { rdOk = 0U; continue; }
    if (mine == EX_UNIMPL_U16 && ref != EX_UNIMPL_U16) rdTodo = 1U;
    else if (mine != ref) rdOk = 0U;
  }
  l01_mdio_ok = (!rdTodo && rdOk) ? 1U : 0U;

  /* --- Mii_Write: dao bit 5 (10HD) cua ANAR, doc lai bang HAL, roi tra ve nhu cu.
         Chi doi ANAR ma khong restart AN thi link khong bi anh huong. --- */
  if (Phy_Read(PHY_REG_ANAR, &orig) == 0 && Phy_Read(PHY_REG_BCR, &bcr0) == 0)
  {
    uint16_t test = (uint16_t)(orig ^ 0x0020U);
    int rc;
    ETH->MACMIIDR = EX_UNIMPL_U16;
    rc = Mii_Write(s_phy, PHY_REG_ANAR, test);
    if (rc == 0 && (ETH->MACMIIDR & 0xFFFFU) == EX_UNIMPL_U16) wrTodo = 1U;   /* khong ai ghi MACMIIDR */
    if (Phy_Read(PHY_REG_ANAR, &rb) == 0) wrOk = (rc == 0) && (rb == test);
    if (rb != orig) (void)Phy_Write(PHY_REG_ANAR, orig);
    /* Phong khi Mii_Write sai dia chi va ghi nham vao BCR: tra BCR ve nhu cu
       (bo qua bit 15 reset va bit 9 restart AN vi hai bit nay tu xoa) */
    if (Phy_Read(PHY_REG_BCR, &bcr1) == 0 && ((bcr1 ^ bcr0) & ~0x8200U) != 0U)
    {
      (void)Phy_Write(PHY_REG_BCR, (uint16_t)((bcr0 & ~0x8200U) | ((bcr0 & 0x1000U) ? 0x0200U : 0U)));
    }
  }
  l01_mdio_wr_ok = (!wrTodo && wrOk) ? 1U : 0U;

  /* SAI uu tien hon TODO: phan nao da viet ma sai thi bao SAI */
  if ((!rdTodo && !rdOk) || (!wrTodo && !wrOk)) l01_ex[EX_MII] = EX_FAIL;
  else if (rdTodo || wrTodo)                    l01_ex[EX_MII] = EX_TODO;
  else                                          l01_ex[EX_MII] = EX_PASS;

  /* --- Mdio_Scan: so voi mot lan quet bang HAL --- */
  {
    uint32_t mine = Mdio_Scan();
    if (mine == EX_UNIMPL_U32)
    {
      l01_ex[EX_SCAN] = EX_TODO;
    }
    else if (!rdTodo && rdOk)
    {
      uint32_t ref = 0;
      for (uint32_t a = 0; a < 32U; a++)
      {
        uint32_t v = 0;
        if (HAL_ETH_ReadPHYRegister(&heth, a, PHY_REG_PHYID1, &v) == HAL_OK && v != 0xFFFFU && v != 0U)
        {
          ref |= (1UL << a);
        }
      }
      Ex_Set(&l01_ex[EX_SCAN], 0, mine == ref);
      l01_scan_mask  = mine;
      l01_scan_first = 0xFFU;
      for (uint32_t a = 0; a < 32U; a++)
      {
        if (mine & (1UL << a)) { l01_scan_first = a; break; }
      }
    }
    else
    {
      l01_ex[EX_SCAN] = EX_NOT_RUN;   /* cho Mii_Read dung da */
    }
  }
  UpdateDone();
  return 0;
}

/* ================================================================== */

static uint16_t ReadOrFlag(uint8_t reg)
{
  uint16_t v = 0;
  if (Mii_Read(s_phy, reg, &v) != 0)
  {
    l01_last_err = -1;
  }
  return v;
}

void L01_Init(void)
{
  uint8_t addr = EthDiag_PhyAddr();
  if (addr != 0xFFU)
  {
    s_phy = addr;
  }

  /* Bai 1.1: doc ID bang ham tu viet va so voi gia tri HAL da doc */
  l01_id1 = ReadOrFlag(PHY_REG_PHYID1);
  l01_id2 = ReadOrFlag(PHY_REG_PHYID2);
  l01_mdio_ok = (l01_id1 == dbg_phy_id1) && (l01_id2 == dbg_phy_id2) && (dbg_phy_id1 != 0U);

  /* Bai tap code: cham phan offline ngay */
  RunOffline();
  s_onlineDone = 0U;
  s_tInit = HAL_GetTick();
}

void L01_MainFunction(void)
{
  switch (l01_cmd)
  {
    case 1:   /* Bai 1.3: dung doc nen de chot latched-low khong bi xoa truoc khi ta doc */
      App_SetNetworkStackRunning(false);
      s_latchArmed = 1U;
      l01_cmd = 0;
      break;

    case 2:
      l01_bsr_read1 = ReadOrFlag(PHY_REG_BSR);   /* gia tri dang chot, doc xong la xoa chot */
      l01_bsr_read2 = ReadOrFlag(PHY_REG_BSR);   /* trang thai hien tai */
      App_SetNetworkStackRunning(true);
      s_latchArmed = 0U;
      l01_cmd = 0;
      break;

    case 3:   /* Bai 1.4: ep 10M full-duplex */
      if (Mii_Write(s_phy, PHY_REG_BCR, 0x0100U) != 0) l01_last_err = -1;
      l01_cmd = 0;
      break;

    case 4:   /* Bai 1.4: bat lai auto-negotiation va restart */
      if (Mii_Write(s_phy, PHY_REG_BCR, 0x3300U) != 0) l01_last_err = -1;
      l01_cmd = 0;
      break;

    case 99:  /* Cham lai bai tap code */
      RunOffline();
      s_onlineDone = 0U;
      s_tInit = HAL_GetTick();
      l01_cmd = 0;
      break;

    default:
      l01_cmd = 0;
      break;
  }

  /* Bai tap code: phan online chay mot lan, sau khi PHY da san sang va khong dang thi nghiem latched-low */
  if (!s_onlineDone && !s_latchArmed && (EthDiag_PhyAddr() != 0xFFU) && (HAL_GetTick() - s_tInit >= 500U))
  {
    if (OnlineOnce() == 0) s_onlineDone = 1U;
    else                   s_tInit = HAL_GetTick();   /* thu lai sau 500 ms */
  }

  /* Bai 1.2: dump 32 thanh ghi moi giay (bo qua luc dang thi nghiem latched-low,
     vi doc BSR o day se xoa chot) */
  if ((HAL_GetTick() - s_tick >= 1000U) && (s_latchArmed == 0U))
  {
    s_tick = HAL_GetTick();
    for (uint8_t r = 0; r < 32U; r++)
    {
      l01_regs[r] = ReadOrFlag(r);
    }
    OnlinePeriodic();
  }
}
