/*
 * EthTrcv.c - Ethernet Transceiver Driver cho LAN8720A.
 * Bai 9: docs/lesson09-ethtrcv.html
 *
 * Theo AUTOSAR R4.4 (rut gon). Duong truy cap PHY:
 *   EthTrcv_xxx -> EthIf_ReadMii/WriteMii -> Eth_ReadMii/WriteMii -> MACMIIAR/MACMIIDR -> MDC/MDIO
 * (R4.x goc: EthTrcv goi thang Eth_ReadMii; ban moi hon di qua EthIf. Ta dung duong qua EthIf.)
 *
 * EthTrcv KHONG tu bao link doi. Theo AUTOSAR, EthIf hoi EthTrcv_GetLinkState dinh ky
 * (EthIf_MainFunctionState o ban moi) roi bao EthSM_TrcvLinkStateChg. Bai 9: bai hoc dong vai do.
 * Doi toc do MAC cho khop PHY: tang tren goi Eth_Stm32_SetSpeedDuplex (API rieng).
 */
#include "EthTrcv.h"
#include "EthIf.h"
#include "stm32f4xx_hal.h"

#define ETHTRCV_CHECK(t) ((s_state == ETHTRCV_STATE_INIT) && ((t) < ETHTRCV_MAX_TRCVS))

static EthTrcv_StateType s_state = ETHTRCV_STATE_UNINIT;
static const EthTrcv_TrcvConfigType *s_cfg = NULL_PTR;
static EthTrcv_Lan8720_DiagType s_diag[ETHTRCV_MAX_TRCVS];

static Std_ReturnType Trcv_Read(uint8 t, uint8 reg, uint16 *val)
{
  if (EthIf_ReadMii(s_cfg[t].CtrlIdx, s_cfg[t].MiiIdx, reg, val) != E_OK)
  {
    s_diag[t].miiErrors++;
    return E_NOT_OK;
  }
  return E_OK;
}

static Std_ReturnType Trcv_Write(uint8 t, uint8 reg, uint16 val)
{
  if (EthIf_WriteMii(s_cfg[t].CtrlIdx, s_cfg[t].MiiIdx, reg, val) != E_OK)
  {
    s_diag[t].miiErrors++;
    return E_NOT_OK;
  }
  return E_OK;
}

static boolean Trcv_IdIsSupported(uint16 id1, uint16 id2)
{
  /* LAN8720A: 0x0007 / 0xC0Fx. LAN8742A (driver BSP goc): 0x0007 / 0xC13x */
  return ((id1 == 0x0007U) && (((id2 & 0xFFF0U) == 0xC0F0U) || ((id2 & 0xFFF0U) == 0xC130U))) ? TRUE : FALSE;
}

void EthTrcv_Init(const EthTrcv_ConfigType *CfgPtr)
{
  uint8 t;
  boolean ok = TRUE;

  s_state = ETHTRCV_STATE_UNINIT;
  if ((CfgPtr == NULL_PTR) || (CfgPtr->TrcvConfig == NULL_PTR) || (CfgPtr->NumTrcvs < ETHTRCV_MAX_TRCVS))
  {
    return;
  }
  s_cfg = CfgPtr->TrcvConfig;

  for (t = 0U; t < ETHTRCV_MAX_TRCVS; t++)
  {
    uint16 id1 = 0U, id2 = 0U, bcr = 0U;

    s_diag[t].linkChanges = 0U;
    s_diag[t].miiErrors   = 0U;
    s_diag[t].detErrors   = 0U;
    s_diag[t].linkState   = ETHTRCV_LINK_STATE_DOWN;

    /* 1. Dung PHY khong? Doc ID qua MDIO */
    if ((Trcv_Read(t, ETHTRCV_REG_ID1, &id1) != E_OK) || (Trcv_Read(t, ETHTRCV_REG_ID2, &id2) != E_OK))
    {
      ok = FALSE;
      continue;
    }
    s_diag[t].phyId1 = id1;
    s_diag[t].phyId2 = id2;
    if (!Trcv_IdIsSupported(id1, id2))
    {
      ok = FALSE;
      continue;
    }

#if (ETHTRCV_RESET_ON_INIT == STD_ON)
    /* 2. Reset mem: BCR bit 15, tu xoa khi xong */
    if (Trcv_Write(t, ETHTRCV_REG_BCR, ETHTRCV_BCR_RESET) == E_OK)
    {
      uint32 t0 = HAL_GetTick();
      do
      {
        (void)Trcv_Read(t, ETHTRCV_REG_BCR, &bcr);
      } while (((bcr & ETHTRCV_BCR_RESET) != 0U) && ((HAL_GetTick() - t0) < ETHTRCV_RESET_TIMEOUT_MS));
    }
#endif

    /* 3. Auto-negotiation hoac ep cung theo cau hinh. Khong dong toi bit PDN (che do nguon):
     *    EthSM/tang tren se goi EthTrcv_SetTransceiverMode. */
    if (Trcv_Read(t, ETHTRCV_REG_BCR, &bcr) != E_OK)
    {
      ok = FALSE;
      continue;
    }
    if (s_cfg[t].AutoNegEnabled)
    {
      if ((bcr & ETHTRCV_BCR_ANEN) == 0U)
      {
        /* chi khoi dong lai AN khi no dang tat, de khong lam rot link dang tot */
        (void)Trcv_Write(t, ETHTRCV_REG_BCR, (uint16)(bcr | ETHTRCV_BCR_ANEN | ETHTRCV_BCR_RESTART_AN));
      }
    }
    else
    {
      bcr &= (uint16)~(ETHTRCV_BCR_ANEN | ETHTRCV_BCR_SPEED_100 | ETHTRCV_BCR_FULL_DUPLEX | ETHTRCV_BCR_RESTART_AN);
      if (s_cfg[t].BaudRate == ETHTRCV_BAUD_RATE_100MBIT)  { bcr |= ETHTRCV_BCR_SPEED_100; }
      if (s_cfg[t].DuplexMode == ETHTRCV_DUPLEX_MODE_FULL) { bcr |= ETHTRCV_BCR_FULL_DUPLEX; }
      (void)Trcv_Write(t, ETHTRCV_REG_BCR, bcr);
    }
  }

  if (ok)
  {
    s_state = ETHTRCV_STATE_INIT;
  }
}

Std_ReturnType EthTrcv_SetTransceiverMode(uint8 TrcvIdx, EthTrcv_ModeType CtrlMode)
{
  uint16 bcr = 0U;

  if (!ETHTRCV_CHECK(TrcvIdx))
  {
    if (TrcvIdx < ETHTRCV_MAX_TRCVS) { s_diag[TrcvIdx].detErrors++; }
    return E_NOT_OK;
  }
  if (Trcv_Read(TrcvIdx, ETHTRCV_REG_BCR, &bcr) != E_OK)
  {
    return E_NOT_OK;
  }

  s_diag[TrcvIdx].lastBcr = bcr;
  if ((CtrlMode == ETHTRCV_MODE_DOWN) && ((bcr & ETHTRCV_BCR_PDN) != 0U))
  {
    return E_OK;                                      /* da DOWN */
  }
  if ((CtrlMode == ETHTRCV_MODE_ACTIVE) && ((bcr & ETHTRCV_BCR_PDN) == 0U))
  {
    return E_OK;                                      /* da ACTIVE: khong dong vao de khong lam rot link */
  }

  if (CtrlMode == ETHTRCV_MODE_DOWN)
  {
    /* LAN8720A datasheet: xoa ANEN truoc khi dat Power Down -> ghi 2 buoc */
    bcr &= (uint16)~(ETHTRCV_BCR_ANEN | ETHTRCV_BCR_RESTART_AN);
    if (Trcv_Write(TrcvIdx, ETHTRCV_REG_BCR, bcr) != E_OK) { return E_NOT_OK; }
    return Trcv_Write(TrcvIdx, ETHTRCV_REG_BCR, (uint16)(bcr | ETHTRCV_BCR_PDN));
  }
  else if (CtrlMode == ETHTRCV_MODE_ACTIVE)
  {
    bcr &= (uint16)~(ETHTRCV_BCR_PDN | ETHTRCV_BCR_RESTART_AN);
    if (Trcv_Write(TrcvIdx, ETHTRCV_REG_BCR, bcr) != E_OK) { return E_NOT_OK; }
    if (s_cfg[TrcvIdx].AutoNegEnabled)
    {
      /* bat lai AN (da xoa khi xuong DOWN) va thuong luong lai tu dau */
      return Trcv_Write(TrcvIdx, ETHTRCV_REG_BCR, (uint16)(bcr | ETHTRCV_BCR_ANEN | ETHTRCV_BCR_RESTART_AN));
    }
    return E_OK;
  }
  else
  {
    s_diag[TrcvIdx].detErrors++;
    return E_NOT_OK;
  }
}

Std_ReturnType EthTrcv_GetTransceiverMode(uint8 TrcvIdx, EthTrcv_ModeType *TrcvModePtr)
{
  uint16 bcr = 0U;

  if (!ETHTRCV_CHECK(TrcvIdx) || (TrcvModePtr == NULL_PTR))
  {
    if (TrcvIdx < ETHTRCV_MAX_TRCVS) { s_diag[TrcvIdx].detErrors++; }
    return E_NOT_OK;
  }
  if (Trcv_Read(TrcvIdx, ETHTRCV_REG_BCR, &bcr) != E_OK)
  {
    return E_NOT_OK;
  }
  s_diag[TrcvIdx].lastBcr = bcr;
  *TrcvModePtr = ((bcr & ETHTRCV_BCR_PDN) != 0U) ? ETHTRCV_MODE_DOWN : ETHTRCV_MODE_ACTIVE;
  return E_OK;
}

Std_ReturnType EthTrcv_StartAutoNegotiation(uint8 TrcvIdx)
{
  uint16 bcr = 0U;

  if (!ETHTRCV_CHECK(TrcvIdx))
  {
    if (TrcvIdx < ETHTRCV_MAX_TRCVS) { s_diag[TrcvIdx].detErrors++; }
    return E_NOT_OK;
  }
  if (Trcv_Read(TrcvIdx, ETHTRCV_REG_BCR, &bcr) != E_OK)
  {
    return E_NOT_OK;
  }
  /* ANEN = 1 va RESTART_AN = 1 (bit tu xoa khi PHY bat dau thuong luong) */
  return Trcv_Write(TrcvIdx, ETHTRCV_REG_BCR, (uint16)(bcr | ETHTRCV_BCR_ANEN | ETHTRCV_BCR_RESTART_AN));
}

Std_ReturnType EthTrcv_GetLinkState(uint8 TrcvIdx, EthTrcv_LinkStateType *LinkStatePtr)
{
  uint16 bsr = 0U;

  if (!ETHTRCV_CHECK(TrcvIdx) || (LinkStatePtr == NULL_PTR))
  {
    if (TrcvIdx < ETHTRCV_MAX_TRCVS) { s_diag[TrcvIdx].detErrors++; }
    return E_NOT_OK;
  }
  /* Bit link cua BSR la latched-low (bai 1, 2): lan doc 1 tra "co rot tu lan doc truoc khong",
   * lan doc 2 tra trang thai hien tai. AUTOSAR hoi trang thai hien tai -> doc 2 lan. */
  if ((Trcv_Read(TrcvIdx, ETHTRCV_REG_BSR, &bsr) != E_OK) ||
      (Trcv_Read(TrcvIdx, ETHTRCV_REG_BSR, &bsr) != E_OK))
  {
    return E_NOT_OK;
  }
  s_diag[TrcvIdx].lastBsr = bsr;
  *LinkStatePtr = ((bsr & ETHTRCV_BSR_LINK) != 0U) ? ETHTRCV_LINK_STATE_ACTIVE : ETHTRCV_LINK_STATE_DOWN;
  return E_OK;
}

/* Doc toc do + duplex dang dung. AN bat: lay tu PHYSCSR [4:2] (chi hop le khi AUTODONE = 1).
 * AN tat: lay tu BCR (gia tri ep cung). Tra E_NOT_OK neu AN chua xong. */
static Std_ReturnType Trcv_GetSpeedDuplex(uint8 t, EthTrcv_BaudRateType *baud, EthTrcv_DuplexModeType *dup)
{
  uint16 bcr = 0U, scsr = 0U;

  if (Trcv_Read(t, ETHTRCV_REG_BCR, &bcr) != E_OK)
  {
    return E_NOT_OK;
  }
  s_diag[t].lastBcr = bcr;

  if ((bcr & ETHTRCV_BCR_ANEN) == 0U)
  {
    *baud = ((bcr & ETHTRCV_BCR_SPEED_100) != 0U) ? ETHTRCV_BAUD_RATE_100MBIT : ETHTRCV_BAUD_RATE_10MBIT;
    *dup  = ((bcr & ETHTRCV_BCR_FULL_DUPLEX) != 0U) ? ETHTRCV_DUPLEX_MODE_FULL : ETHTRCV_DUPLEX_MODE_HALF;
    return E_OK;
  }

  if (Trcv_Read(t, ETHTRCV_REG_PHYSCSR, &scsr) != E_OK)
  {
    return E_NOT_OK;
  }
  s_diag[t].lastPhyscsr = scsr;
  if ((scsr & ETHTRCV_PHYSCSR_AUTODONE) == 0U)
  {
    return E_NOT_OK;
  }
  switch ((scsr & ETHTRCV_PHYSCSR_SPEED_MSK) >> 2)
  {
    case 1U: *baud = ETHTRCV_BAUD_RATE_10MBIT;  *dup = ETHTRCV_DUPLEX_MODE_HALF; break;
    case 5U: *baud = ETHTRCV_BAUD_RATE_10MBIT;  *dup = ETHTRCV_DUPLEX_MODE_FULL; break;
    case 2U: *baud = ETHTRCV_BAUD_RATE_100MBIT; *dup = ETHTRCV_DUPLEX_MODE_HALF; break;
    case 6U: *baud = ETHTRCV_BAUD_RATE_100MBIT; *dup = ETHTRCV_DUPLEX_MODE_FULL; break;
    default: return E_NOT_OK;
  }
  return E_OK;
}

Std_ReturnType EthTrcv_GetBaudRate(uint8 TrcvIdx, EthTrcv_BaudRateType *BaudRatePtr)
{
  EthTrcv_DuplexModeType dup;

  if (!ETHTRCV_CHECK(TrcvIdx) || (BaudRatePtr == NULL_PTR))
  {
    if (TrcvIdx < ETHTRCV_MAX_TRCVS) { s_diag[TrcvIdx].detErrors++; }
    return E_NOT_OK;
  }
  return Trcv_GetSpeedDuplex(TrcvIdx, BaudRatePtr, &dup);
}

Std_ReturnType EthTrcv_GetDuplexMode(uint8 TrcvIdx, EthTrcv_DuplexModeType *DuplexModePtr)
{
  EthTrcv_BaudRateType baud;

  if (!ETHTRCV_CHECK(TrcvIdx) || (DuplexModePtr == NULL_PTR))
  {
    if (TrcvIdx < ETHTRCV_MAX_TRCVS) { s_diag[TrcvIdx].detErrors++; }
    return E_NOT_OK;
  }
  return Trcv_GetSpeedDuplex(TrcvIdx, &baud, DuplexModePtr);
}

/* Cap nhat trang thai link luu tam + dem so lan doi (de chan doan). Khong bao len tang tren. */
void EthTrcv_MainFunction(void)
{
  uint8 t;

  if (s_state != ETHTRCV_STATE_INIT)
  {
    return;
  }
  for (t = 0U; t < ETHTRCV_MAX_TRCVS; t++)
  {
    EthTrcv_LinkStateType ls;
    if (EthTrcv_GetLinkState(t, &ls) == E_OK)
    {
      if (ls != s_diag[t].linkState)
      {
        s_diag[t].linkChanges++;
        s_diag[t].linkState = ls;
      }
    }
  }
}

#if (ETHTRCV_VERSION_INFO_API == STD_ON)
void EthTrcv_GetVersionInfo(Std_VersionInfoType *VersionInfoPtr)
{
  if (VersionInfoPtr == NULL_PTR)
  {
    return;
  }
  VersionInfoPtr->vendorID = ETHTRCV_VENDOR_ID;
  VersionInfoPtr->moduleID = ETHTRCV_MODULE_ID;
  VersionInfoPtr->sw_major_version = ETHTRCV_SW_MAJOR_VERSION;
  VersionInfoPtr->sw_minor_version = ETHTRCV_SW_MINOR_VERSION;
  VersionInfoPtr->sw_patch_version = ETHTRCV_SW_PATCH_VERSION;
}
#endif

void EthTrcv_Lan8720_GetDiag(uint8 TrcvIdx, EthTrcv_Lan8720_DiagType *DiagPtr)
{
  if ((TrcvIdx < ETHTRCV_MAX_TRCVS) && (DiagPtr != NULL_PTR))
  {
    *DiagPtr = s_diag[TrcvIdx];
  }
}
