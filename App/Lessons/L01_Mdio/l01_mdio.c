/*
 * l01_mdio.c - Bai 01: tu doc/ghi thanh ghi PHY qua MDIO, khong dung HAL.
 * Ly thuyet va loi giai: docs/lesson01-mac-phy-mdio.html, muc 7.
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
 */
#include "l01_mdio.h"
#include "app_main.h"
#include "eth_diag.h"
#include "main.h"

#define MII_TIMEOUT_MS  5U

#define PHY_REG_BCR     0U
#define PHY_REG_BSR     1U
#define PHY_REG_PHYID1  2U
#define PHY_REG_PHYID2  3U

volatile uint16_t l01_id1       = 0;
volatile uint16_t l01_id2       = 0;
volatile uint32_t l01_mdio_ok   = 0;
volatile uint16_t l01_regs[32]  = {0};
volatile uint32_t l01_cmd       = 0;
volatile uint16_t l01_bsr_read1 = 0;
volatile uint16_t l01_bsr_read2 = 0;
volatile int32_t  l01_last_err  = 0;   /* -1 = Mii_Read/Mii_Write bi timeout */

static uint8_t  s_phy  = 1U;
static uint32_t s_tick = 0;
static uint8_t  s_latchArmed = 0U;   /* 1 = dang cho rut/cam cap, khong duoc doc BSR */

/* ===================== BAI 1.1: viet 2 ham nay ===================== */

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
}

void L01_MainFunction(void)
{
  switch (l01_cmd)
  {
    case 1:   /* Bai 1.3: dung doc nen de chot latched-low khong bi xoa truoc khi ta doc */
      App_SetBackgroundPhyPolling(false);
      s_latchArmed = 1U;
      l01_cmd = 0;
      break;

    case 2:
      l01_bsr_read1 = ReadOrFlag(PHY_REG_BSR);   /* gia tri dang chot, doc xong la xoa chot */
      l01_bsr_read2 = ReadOrFlag(PHY_REG_BSR);   /* trang thai hien tai */
      App_SetBackgroundPhyPolling(true);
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

    default:
      l01_cmd = 0;
      break;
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
  }
}
