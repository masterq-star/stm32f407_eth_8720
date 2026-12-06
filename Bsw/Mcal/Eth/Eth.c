/*
 * Eth.c - Eth Driver (MCAL) cho STM32F407, viet thang tren thanh ghi (khong dung HAL_ETH_*).
 * Bai 8: docs/lesson08-eth-driver.html
 *
 * Theo AUTOSAR R4.4 SWS Ethernet Driver, rut gon:
 *   - 1 controller (ETH), 1 FIFO Rx, 1 FIFO Tx, khong VLAN/QoS trong driver.
 *   - Chi polling: khong bat ngat ETH (EthCtrlEnableRxInterrupt / TxInterrupt = OFF).
 *     EthIf_MainFunctionRx goi Eth_Receive, EthIf_MainFunctionTx goi Eth_TxConfirmation.
 *   - Descriptor dang thuong (4 word, DMABMR.EDE = 0), chain mode (RCH/TCH), do driver tu cap phat
 *     trong SRAM. GPIO va clock RMII da duoc HAL_ETH_MspInit (ethernetif.c) cau hinh luc khoi dong;
 *     driver nay khong dung lai chan GPIO.
 *   - Det: khong co module Det; loi tham so duoc dem vao s_stats.detErrors.
 *
 * LECH SWS (co chu y):
 *   - Eth_SetControllerMode thuc hien dong bo (khong goi EthIf_CtrlModeIndication).
 *   - Eth_UpdatePhysAddrFilter chi ho tro broadcast (promiscuous) va multicast (PAM).
 *   - Eth_Stm32_SetSpeedDuplex, Eth_Stm32_GetStats, Eth_Stm32_Get*DescRing la API rieng.
 *   - Eth_Stm32_TransmitSrc (bai 17): nhu Eth_Transmit nhung chon MAC nguon (cho switch mem EthSwt).
 */
#include "Eth.h"
#include "EthIf_Cbk.h"
#include "stm32f4xx_hal.h"
#include <string.h>

/* ------------------------------------------------------------------ */
/* Du lieu noi bo                                                      */
/* ------------------------------------------------------------------ */

#define ETH_TXBUF_FREE    0U   /* trong, co the cap */
#define ETH_TXBUF_LOCKED  1U   /* da cap cho tang tren qua Eth_ProvideTxBuffer, chua Transmit */
#define ETH_TXBUF_QUEUED  2U   /* da trao cho DMA, cho Eth_TxConfirmation */
#define ETH_NO_BUF        0xFFU

#define ETH_CHECK_CTRL(c)  ((s_state == ETH_STATE_INIT) && ((c) < ETH_MAX_CTRLS_SUPPORTED))

/* Descriptor va buffer: phai nam o SRAM (0x2000_0000), can le 4 byte. Mac dinh .bss nam o RAM. */
static Eth_Stm32_DescType s_rxDesc[ETH_RX_BUF_TOTAL] __attribute__((aligned(4)));
static Eth_Stm32_DescType s_txDesc[ETH_TX_BUF_TOTAL] __attribute__((aligned(4)));
static uint8 s_rxBuf[ETH_RX_BUF_TOTAL][ETH_RX_BUF_LEN_BYTE] __attribute__((aligned(4)));
static uint8 s_txBuf[ETH_TX_BUF_TOTAL][ETH_TX_BUF_LEN_BYTE] __attribute__((aligned(4)));

static Eth_StateType s_state = ETH_STATE_UNINIT;
static Eth_ModeType  s_mode  = ETH_MODE_DOWN;
static const Eth_CtrlConfigType *s_cfg = NULL_PTR;
static uint8 s_mac[6];

static uint32 s_rxIdx;                          /* descriptor Rx tiep theo CPU se xem */
static uint8  s_txBufState[ETH_TX_BUF_TOTAL];   /* ETH_TXBUF_* */
static boolean s_txBufConf[ETH_TX_BUF_TOTAL];   /* TRUE = can goi EthIf_TxConfirmation */
static uint8  s_txDescBuf[ETH_TX_BUF_TOTAL];    /* descriptor d dang chua buffer nao */
static uint32 s_txHead;                         /* descriptor Tx tiep theo se dien */
static uint32 s_txTail;                         /* descriptor Tx cu nhat chua xac nhan */
static uint32 s_txPending;                      /* so descriptor dang QUEUED */
static uint32 s_mcastRefs;                      /* so dia chi multicast da them vao bo loc */

static Eth_Stm32_StatsType s_stats;

/* ------------------------------------------------------------------ */
/* Ham phu                                                             */
/* ------------------------------------------------------------------ */

static void Eth_DetError(void)
{
  s_stats.detErrors++;
}

static void Eth_ShortDelay(void)
{
  for (volatile uint32 i = 0U; i < ETH_REG_WRITE_DELAY_LOOPS; i++)
  {
  }
}

/* Ghi MACCR roi doc lai + cho, ghi lai: MAC can it nhat 4 chu ky TX_CLK/RX_CLK de "thay" gia tri moi
 * (RM0090; HAL lam giong vay trong ETH_SetMACConfig) */
static void Eth_WriteMaccr(uint32 val)
{
  ETH->MACCR = val;
  val = ETH->MACCR;
  Eth_ShortDelay();
  ETH->MACCR = val;
}

static void Eth_FlushTxFifo(void)
{
  uint32 t0 = HAL_GetTick();
  ETH->DMAOMR |= ETH_DMAOMR_FTF;
  while ((ETH->DMAOMR & ETH_DMAOMR_FTF) != 0U)
  {
    if ((HAL_GetTick() - t0) > ETH_FLUSH_TIMEOUT_MS)
    {
      break;
    }
  }
}

/* Chon MDC = HCLK / x sao cho MDC <= 2.5 MHz (chuan IEEE 802.3). 168 MHz -> /102 = 1.65 MHz */
static void Eth_SetMdcClockRange(void)
{
  uint32 hclk = HAL_RCC_GetHCLKFreq();
  uint32 cr;

  if (hclk < 35000000U)       { cr = ETH_MACMIIAR_CR_Div16; }
  else if (hclk < 60000000U)  { cr = ETH_MACMIIAR_CR_Div26; }
  else if (hclk < 100000000U) { cr = ETH_MACMIIAR_CR_Div42; }
  else if (hclk < 150000000U) { cr = ETH_MACMIIAR_CR_Div62; }
  else                        { cr = ETH_MACMIIAR_CR_Div102; }

  ETH->MACMIIAR = (ETH->MACMIIAR & ~ETH_MACMIIAR_CR) | cr;
}

static void Eth_WriteMacAddrRegs(const uint8 *mac)
{
  /* MACA0HR: byte 5,4 ; MACA0LR: byte 3,2,1,0 (byte 0 la byte gui dau tien tren day) */
  ETH->MACA0HR = ((uint32)mac[5] << 8) | (uint32)mac[4];
  ETH->MACA0LR = ((uint32)mac[3] << 24) | ((uint32)mac[2] << 16) | ((uint32)mac[1] << 8) | (uint32)mac[0];
}

/* Dung lai 2 vong descriptor. Chi goi khi DMA Rx/Tx dang DUNG (DMARDLAR/DMATDLAR chi ghi duoc luc do) */
static void Eth_BuildRings(void)
{
  uint32 i;

  for (i = 0U; i < ETH_RX_BUF_TOTAL; i++)
  {
    s_rxDesc[i].Des1 = ETH_STM32_RDES1_RCH | (ETH_RX_BUF_LEN_BYTE & ETH_STM32_RDES1_RBS1);
    s_rxDesc[i].Des2 = (uint32)&s_rxBuf[i][0];
    s_rxDesc[i].Des3 = (uint32)&s_rxDesc[(i + 1U) % ETH_RX_BUF_TOTAL];
    s_rxDesc[i].Des0 = ETH_STM32_RDES0_OWN;          /* trao cho DMA: san sang nhan */
  }
  for (i = 0U; i < ETH_TX_BUF_TOTAL; i++)
  {
    s_txDesc[i].Des1 = 0U;
    s_txDesc[i].Des2 = 0U;
    s_txDesc[i].Des3 = (uint32)&s_txDesc[(i + 1U) % ETH_TX_BUF_TOTAL];
    s_txDesc[i].Des0 = ETH_STM32_TDES0_TCH;          /* OWN = 0: CPU giu */
    s_txBufState[i] = ETH_TXBUF_FREE;
    s_txBufConf[i]  = FALSE;
    s_txDescBuf[i]  = ETH_NO_BUF;
  }
  s_rxIdx = 0U;
  s_txHead = 0U;
  s_txTail = 0U;
  s_txPending = 0U;

  __DMB();
  ETH->DMARDLAR = (uint32)&s_rxDesc[0];
  ETH->DMATDLAR = (uint32)&s_txDesc[0];
}

static void Eth_StopMacDma(void)
{
  ETH->DMAOMR &= ~(ETH_DMAOMR_ST | ETH_DMAOMR_SR);   /* dung DMA gui + nhan */
  Eth_WriteMaccr(ETH->MACCR & ~ETH_MACCR_RE);         /* dung MAC nhan */
  Eth_FlushTxFifo();
  Eth_WriteMaccr(ETH->MACCR & ~ETH_MACCR_TE);         /* dung MAC gui */
}

/* ------------------------------------------------------------------ */
/* API chuan                                                           */
/* ------------------------------------------------------------------ */

void Eth_Init(const Eth_ConfigType *CfgPtr)
{
  uint32 t0;
  uint32 maccr;

  if ((CfgPtr == NULL_PTR) || (CfgPtr->CtrlConfig == NULL_PTR) || (CfgPtr->NumCtrls < 1U))
  {
    Eth_DetError();
    return;
  }

  memset(&s_stats, 0, sizeof(s_stats));
  s_cfg   = &CfgPtr->CtrlConfig[0];
  s_state = ETH_STATE_UNINIT;
  s_mode  = ETH_MODE_DOWN;
  s_mcastRefs = 0U;
  memcpy(s_mac, s_cfg->PhysAddr, sizeof(s_mac));

  /* 1. Clock ETH (CubeMX da bat trong HAL_ETH_MspInit; bat lai khong hai) */
  RCC->AHB1ENR |= RCC_AHB1ENR_ETHMACEN | RCC_AHB1ENR_ETHMACTXEN | RCC_AHB1ENR_ETHMACRXEN;
  (void)RCC->AHB1ENR;

  /* 2. RMII: HAL_ETH_Init da chon SYSCFG_PMC.MII_RMII_SEL = 1. Chi dat neu thieu
   *    (RM0090: phai chon truoc khi reset MAC; buoc 4 ben duoi la reset) */
  RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
  (void)RCC->APB2ENR;
  if ((SYSCFG->PMC & SYSCFG_PMC_MII_RMII_SEL) == 0U)
  {
    SYSCFG->PMC |= SYSCFG_PMC_MII_RMII_SEL;
    (void)SYSCFG->PMC;
  }

  /* 3. Neu ai do (HAL) dang chay MAC/DMA thi dung lai truoc */
  ETH->DMAOMR &= ~(ETH_DMAOMR_ST | ETH_DMAOMR_SR);
  ETH->MACCR  &= ~(ETH_MACCR_TE | ETH_MACCR_RE);

  /* 4. Software reset toan bo MAC + DMA. Bit SR chi tu xoa khi co clock RMII (REF_CLK 50 MHz) */
  ETH->DMABMR |= ETH_DMABMR_SR;
  t0 = HAL_GetTick();
  while ((ETH->DMABMR & ETH_DMABMR_SR) != 0U)
  {
    if ((HAL_GetTick() - t0) > ETH_SWRESET_TIMEOUT_MS)
    {
      s_stats.resetTimeout++;
      return;                         /* giu ETH_STATE_UNINIT: moi API khac se tu choi */
    }
  }

  /* 5. MDC (reset vua xoa MACMIIAR.CR) */
  Eth_SetMdcClockRange();

  /* 6. MAC: toc do/duplex mac dinh, IFG 96 bit, chua bat TE/RE.
   *    Khong bat CSTF/APCS: CRC luon nam trong FL, Eth_Receive tu tru 4 byte. */
  maccr = ETH_MACCR_IFG_96Bit;
  if (s_cfg->Default100M)       { maccr |= ETH_MACCR_FES; }
  if (s_cfg->DefaultFullDuplex) { maccr |= ETH_MACCR_DM; }
#if (ETH_RX_CHECKSUM_OFFLOAD == STD_ON)
  maccr |= ETH_MACCR_IPCO;
#endif
  Eth_WriteMaccr(maccr);

  /* Bo loc: unicast dung MAC cua minh + broadcast; multicast tuy cau hinh */
  ETH->MACFFR = (s_cfg->PassAllMulticast ? ETH_MACFFR_PAM : 0U);
  ETH->MACFCR = 0U;                                  /* khong dung pause frame */
  Eth_WriteMacAddrRegs(s_mac);

  /* Tat ngat MMC/PMT/timestamp (khong dung ngat) */
  ETH->MACIMR  |= ETH_MACIMR_TSTIM | ETH_MACIMR_PMTIM;
  ETH->MMCRIMR |= ETH_MMCRIMR_RGUFM | ETH_MMCRIMR_RFAEM | ETH_MMCRIMR_RFCEM;
  ETH->MMCTIMR |= ETH_MMCTIMR_TGFM | ETH_MMCTIMR_TGFMSCM | ETH_MMCTIMR_TGFSCM;

  /* 7. DMA: burst 32 beat co dinh, dia chi can le, PBL rieng cho Rx/Tx, descriptor 4 word (EDE = 0) */
  ETH->DMABMR = ETH_DMABMR_AAB | ETH_DMABMR_FB | ETH_DMABMR_USP |
                (32UL << 17) |     /* RDP: Rx burst 32 beat */
                (32UL << 8);       /* PBL: Tx burst 32 beat */
  /* Store-and-forward ca 2 chieu (bat buoc de chen checksum Tx), operate on second frame */
  ETH->DMAOMR = ETH_DMAOMR_RSF | ETH_DMAOMR_TSF | ETH_DMAOMR_OSF;
  ETH->DMAIER = 0U;                                  /* polling */
  ETH->DMASR  = 0x0001E7FFUL;                        /* xoa moi co trang thai (ghi 1 de xoa) */

  /* 8. Vong descriptor */
  Eth_BuildRings();

  s_state = ETH_STATE_INIT;
}

Std_ReturnType Eth_SetControllerMode(uint8 CtrlIdx, Eth_ModeType CtrlMode)
{
  if (!ETH_CHECK_CTRL(CtrlIdx))
  {
    Eth_DetError();
    return E_NOT_OK;
  }

  if (CtrlMode == ETH_MODE_ACTIVE)
  {
    if (s_mode != ETH_MODE_ACTIVE)
    {
      /* Moi lan bat lai: dung lai vong descriptor tu dau, moi buffer Tx ve trang thai trong */
      Eth_BuildRings();
      Eth_WriteMaccr(ETH->MACCR | ETH_MACCR_TE);     /* MAC gui */
      Eth_WriteMaccr(ETH->MACCR | ETH_MACCR_RE);     /* MAC nhan */
      Eth_FlushTxFifo();
      ETH->DMAOMR |= ETH_DMAOMR_ST;                  /* DMA gui */
      ETH->DMAOMR |= ETH_DMAOMR_SR;                  /* DMA nhan: bat dau doc descriptor Rx */
      s_mode = ETH_MODE_ACTIVE;
    }
    return E_OK;
  }
  else if (CtrlMode == ETH_MODE_DOWN)
  {
    if (s_mode != ETH_MODE_DOWN)
    {
      Eth_StopMacDma();
      s_mode = ETH_MODE_DOWN;
    }
    return E_OK;
  }
  else
  {
    Eth_DetError();
    return E_NOT_OK;
  }
}

Std_ReturnType Eth_GetControllerMode(uint8 CtrlIdx, Eth_ModeType *CtrlModePtr)
{
  if (!ETH_CHECK_CTRL(CtrlIdx) || (CtrlModePtr == NULL_PTR))
  {
    Eth_DetError();
    return E_NOT_OK;
  }
  *CtrlModePtr = s_mode;
  return E_OK;
}

void Eth_GetPhysAddr(uint8 CtrlIdx, uint8 *PhysAddrPtr)
{
  if (!ETH_CHECK_CTRL(CtrlIdx) || (PhysAddrPtr == NULL_PTR))
  {
    Eth_DetError();
    return;
  }
  memcpy(PhysAddrPtr, s_mac, 6U);
}

void Eth_SetPhysAddr(uint8 CtrlIdx, const uint8 *PhysAddrPtr)
{
  if (!ETH_CHECK_CTRL(CtrlIdx) || (PhysAddrPtr == NULL_PTR))
  {
    Eth_DetError();
    return;
  }
  memcpy(s_mac, PhysAddrPtr, 6U);
  Eth_WriteMacAddrRegs(s_mac);
}

Std_ReturnType Eth_UpdatePhysAddrFilter(uint8 CtrlIdx, const uint8 *PhysAddrPtr, Eth_FilterActionType Action)
{
  static const uint8 bc[6] = { 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU };

  if (!ETH_CHECK_CTRL(CtrlIdx) || (PhysAddrPtr == NULL_PTR))
  {
    Eth_DetError();
    return E_NOT_OK;
  }

  if (memcmp(PhysAddrPtr, bc, 6U) == 0)
  {
    /* SWS: them broadcast = mo bo loc hoan toan (promiscuous), bot = dong lai */
    if (Action == ETH_ADD_TO_FILTER) { ETH->MACFFR |= ETH_MACFFR_PM; }
    else                             { ETH->MACFFR &= ~ETH_MACFFR_PM; }
    return E_OK;
  }
  if ((PhysAddrPtr[0] & 0x01U) != 0U)
  {
    /* Multicast: driver nay khong co bang hash, dung "nhan moi multicast" (PAM) co dem tham chieu */
    if (Action == ETH_ADD_TO_FILTER) { s_mcastRefs++; }
    else if (s_mcastRefs > 0U)       { s_mcastRefs--; }
    else                             { /* khong co gi de bot */ }

    if ((s_mcastRefs > 0U) || s_cfg->PassAllMulticast) { ETH->MACFFR |= ETH_MACFFR_PAM; }
    else                                               { ETH->MACFFR &= ~ETH_MACFFR_PAM; }
    return E_OK;
  }
  return E_NOT_OK;   /* unicast phu: chua ho tro (MACA1..3 chua dung) */
}

/* MDIO: ghi MACMIIAR (dia chi PHY, so thanh ghi, MW, MB) roi cho MB ve 0. Giu nguyen CR (MDC). */
static Std_ReturnType Eth_MiiAccess(uint8 TrcvIdx, uint8 RegIdx, boolean write)
{
  uint32 t0;
  uint32 v;

  if ((ETH->MACMIIAR & ETH_MACMIIAR_MB) != 0U)
  {
    return E_NOT_OK;                                  /* lan truy cap truoc chua xong */
  }
  v  = ETH->MACMIIAR & ETH_MACMIIAR_CR;
  v |= ((uint32)TrcvIdx << 11) & ETH_MACMIIAR_PA;
  v |= ((uint32)RegIdx << 6) & ETH_MACMIIAR_MR;
  if (write) { v |= ETH_MACMIIAR_MW; }
  v |= ETH_MACMIIAR_MB;
  ETH->MACMIIAR = v;

  t0 = HAL_GetTick();
  while ((ETH->MACMIIAR & ETH_MACMIIAR_MB) != 0U)
  {
    if ((HAL_GetTick() - t0) > ETH_MII_TIMEOUT_MS)
    {
      s_stats.miiTimeout++;
      return E_NOT_OK;
    }
  }
  return E_OK;
}

Std_ReturnType Eth_WriteMii(uint8 CtrlIdx, uint8 TrcvIdx, uint8 RegIdx, uint16 RegVal)
{
  if (!ETH_CHECK_CTRL(CtrlIdx) || !s_cfg->EnableMii || (TrcvIdx > 31U) || (RegIdx > 31U))
  {
    Eth_DetError();
    return E_NOT_OK;
  }
  ETH->MACMIIDR = RegVal;                             /* du lieu phai co truoc khi dat MB */
  return Eth_MiiAccess(TrcvIdx, RegIdx, TRUE);
}

Std_ReturnType Eth_ReadMii(uint8 CtrlIdx, uint8 TrcvIdx, uint8 RegIdx, uint16 *RegValPtr)
{
  if (!ETH_CHECK_CTRL(CtrlIdx) || !s_cfg->EnableMii || (TrcvIdx > 31U) || (RegIdx > 31U) ||
      (RegValPtr == NULL_PTR))
  {
    Eth_DetError();
    return E_NOT_OK;
  }
  if (Eth_MiiAccess(TrcvIdx, RegIdx, FALSE) != E_OK)
  {
    return E_NOT_OK;
  }
  *RegValPtr = (uint16)(ETH->MACMIIDR & 0xFFFFU);
  return E_OK;
}

BufReq_ReturnType Eth_ProvideTxBuffer(uint8 CtrlIdx, uint8 Priority, Eth_BufIdxType *BufIdxPtr,
                                      uint8 **BufPtr, uint16 *LenBytePtr)
{
  uint32 i;
  (void)Priority;                                     /* 1 FIFO Tx: bo qua uu tien */

  if (!ETH_CHECK_CTRL(CtrlIdx) || (BufIdxPtr == NULL_PTR) || (BufPtr == NULL_PTR) || (LenBytePtr == NULL_PTR))
  {
    Eth_DetError();
    return BUFREQ_E_NOT_OK;
  }
  if (s_mode != ETH_MODE_ACTIVE)
  {
    return BUFREQ_E_NOT_OK;
  }
  if (*LenBytePtr > ETH_MAX_PAYLOAD_LEN)
  {
    *LenBytePtr = ETH_MAX_PAYLOAD_LEN;                /* bao cho tang tren biet toi da duoc bao nhieu */
    return BUFREQ_E_OVFL;
  }

  for (i = 0U; i < ETH_TX_BUF_TOTAL; i++)
  {
    if (s_txBufState[i] == ETH_TXBUF_FREE)
    {
      s_txBufState[i] = ETH_TXBUF_LOCKED;
      *BufIdxPtr = (Eth_BufIdxType)i;
      *BufPtr = &s_txBuf[i][ETH_HEADER_LEN];          /* tang tren chi viet payload */
      return BUFREQ_OK;
    }
  }
  s_stats.txBusy++;
  return BUFREQ_E_BUSY;
}

/* Than chung cua Eth_Transmit va Eth_Stm32_TransmitSrc. SrcAddrPtr = MAC nguon ghi vao header. */
static Std_ReturnType Eth_TransmitInt(uint8 CtrlIdx, Eth_BufIdxType BufIdx, Eth_FrameType FrameType,
                                      boolean TxConfirmation, uint16 LenByte, const uint8 *PhysAddrPtr,
                                      const uint8 *SrcAddrPtr)
{
  Eth_Stm32_DescType *d;
  uint8 *frame;

  if (!ETH_CHECK_CTRL(CtrlIdx) || (BufIdx >= ETH_TX_BUF_TOTAL) || (PhysAddrPtr == NULL_PTR) ||
      (s_txBufState[BufIdx] != ETH_TXBUF_LOCKED) || (LenByte > ETH_MAX_PAYLOAD_LEN))
  {
    Eth_DetError();
    return E_NOT_OK;
  }
  if (LenByte == 0U)
  {
    s_txBufState[BufIdx] = ETH_TXBUF_FREE;            /* tang tren bo buffer, khong gui */
    return E_OK;
  }
  if (s_mode != ETH_MODE_ACTIVE)
  {
    return E_NOT_OK;
  }

  d = &s_txDesc[s_txHead];
  if (((d->Des0 & ETH_STM32_TDES0_OWN) != 0U) || (s_txDescBuf[s_txHead] != ETH_NO_BUF))
  {
    return E_NOT_OK;                                  /* khong xay ra vi so descriptor = so buffer */
  }

  /* 1. Header Ethernet: MAC dich | MAC nguon | EtherType (big endian) */
  frame = &s_txBuf[BufIdx][0];
  memcpy(&frame[0], PhysAddrPtr, 6U);
  memcpy(&frame[6], SrcAddrPtr, 6U);
  frame[12] = (uint8)(FrameType >> 8);
  frame[13] = (uint8)(FrameType & 0xFFU);

  /* 2. Descriptor: dia chi + do dai, roi moi dat OWN (sau cung, sau rao bo nho) */
  d->Des2 = (uint32)frame;
  d->Des1 = ((uint32)LenByte + ETH_HEADER_LEN) & ETH_STM32_TDES1_TBS1;
  __DMB();
  /* FS + LS: ca frame trong 1 buffer. CIC = 11: phan cung chen checksum IP/TCP/UDP/ICMP.
   * MAC tu them padding (frame < 60 byte) va CRC vi DC = DP = 0. */
  d->Des0 = ETH_STM32_TDES0_OWN | ETH_STM32_TDES0_FS | ETH_STM32_TDES0_LS |
            ETH_STM32_TDES0_CIC_FULL | ETH_STM32_TDES0_TCH;
  __DMB();

  s_txDescBuf[s_txHead] = (uint8)BufIdx;
  s_txBufState[BufIdx] = ETH_TXBUF_QUEUED;
  s_txBufConf[BufIdx]  = TxConfirmation;
  s_txHead = (s_txHead + 1U) % ETH_TX_BUF_TOTAL;
  s_txPending++;
  s_stats.txFrames++;

  /* 3. Danh thuc DMA gui (dang o trang thai suspended vi gap descriptor OWN = 0) */
  if ((ETH->DMASR & ETH_DMASR_TBUS) != 0U)
  {
    ETH->DMASR = ETH_DMASR_TBUS;
  }
  ETH->DMATPDR = 0U;
  return E_OK;
}

Std_ReturnType Eth_Transmit(uint8 CtrlIdx, Eth_BufIdxType BufIdx, Eth_FrameType FrameType,
                            boolean TxConfirmation, uint16 LenByte, const uint8 *PhysAddrPtr)
{
  return Eth_TransmitInt(CtrlIdx, BufIdx, FrameType, TxConfirmation, LenByte, PhysAddrPtr, s_mac);
}

/* Bai 17 (rieng, KHONG co trong SWS): gui voi MAC nguon khac MAC cua controller. Switch mem trong
 * EthSwt dung de gui frame cua "ECU ao" ra cong vat ly. SrcAddrPtr = NULL_PTR: dung MAC cua minh. */
Std_ReturnType Eth_Stm32_TransmitSrc(uint8 CtrlIdx, Eth_BufIdxType BufIdx, Eth_FrameType FrameType,
                                     boolean TxConfirmation, uint16 LenByte, const uint8 *PhysAddrPtr,
                                     const uint8 *SrcAddrPtr)
{
  return Eth_TransmitInt(CtrlIdx, BufIdx, FrameType, TxConfirmation, LenByte, PhysAddrPtr,
                         (SrcAddrPtr != NULL_PTR) ? SrcAddrPtr : s_mac);
}

void Eth_TxConfirmation(uint8 CtrlIdx)
{
  if (!ETH_CHECK_CTRL(CtrlIdx))
  {
    Eth_DetError();
    return;
  }

  while (s_txPending > 0U)
  {
    Eth_Stm32_DescType *d = &s_txDesc[s_txTail];
    uint32 des0 = d->Des0;
    uint8 buf;
    Std_ReturnType result;
    boolean conf;

    if ((des0 & ETH_STM32_TDES0_OWN) != 0U)
    {
      break;                                          /* DMA chua gui xong frame nay */
    }
    buf = s_txDescBuf[s_txTail];
    result = ((des0 & ETH_STM32_TDES0_ES) != 0U) ? E_NOT_OK : E_OK;
    if (result == E_OK) { s_stats.txConfirmed++; } else { s_stats.txErrors++; }

    conf = (buf < ETH_TX_BUF_TOTAL) ? s_txBufConf[buf] : FALSE;
    s_txDescBuf[s_txTail] = ETH_NO_BUF;
    if (buf < ETH_TX_BUF_TOTAL)
    {
      s_txBufState[buf] = ETH_TXBUF_FREE;             /* tra buffer TRUOC callback: tang tren xin lai duoc ngay */
      s_txBufConf[buf]  = FALSE;
    }
    s_txTail = (s_txTail + 1U) % ETH_TX_BUF_TOTAL;
    s_txPending--;

    if (conf)
    {
      EthIf_TxConfirmation(CtrlIdx, (Eth_BufIdxType)buf, result);
    }
  }
}

void Eth_Receive(uint8 CtrlIdx, uint8 FifoIdx, Eth_RxStatusType *RxStatusPtr)
{
  Eth_Stm32_DescType *d;
  uint32 des0;

  if (RxStatusPtr == NULL_PTR)
  {
    Eth_DetError();
    return;
  }
  *RxStatusPtr = ETH_NOT_RECEIVED;
  if (!ETH_CHECK_CTRL(CtrlIdx) || (FifoIdx != 0U))
  {
    Eth_DetError();
    return;
  }
  if (s_mode != ETH_MODE_ACTIVE)
  {
    return;
  }

  d = &s_rxDesc[s_rxIdx];
  des0 = d->Des0;
  if ((des0 & ETH_STM32_RDES0_OWN) != 0U)
  {
    return;                                           /* DMA van giu: chua co frame */
  }

  /* Frame tot: nam tron trong 1 descriptor (FS + LS), khong loi (ES = 0) */
  if (((des0 & (ETH_STM32_RDES0_FS | ETH_STM32_RDES0_LS)) == (ETH_STM32_RDES0_FS | ETH_STM32_RDES0_LS)) &&
      ((des0 & ETH_STM32_RDES0_ES) == 0U))
  {
    uint32 fl = (des0 & ETH_STM32_RDES0_FL_MSK) >> ETH_STM32_RDES0_FL_POS;   /* gom 4 byte CRC */
    if (fl >= (ETH_HEADER_LEN + 4U))
    {
      const uint8 *frame = &s_rxBuf[s_rxIdx][0];
      Eth_FrameType type = (Eth_FrameType)(((uint16)frame[12] << 8) | frame[13]);
      boolean isBc = ((frame[0] & frame[1] & frame[2] & frame[3] & frame[4] & frame[5]) == 0xFFU) ? TRUE : FALSE;
      uint16 len = (uint16)(fl - 4U - ETH_HEADER_LEN);

      s_stats.rxFrames++;
      /* Con tro chi hop le trong luc callback chay: sau khi return, descriptor ve lai DMA */
      EthIf_RxIndication(CtrlIdx, type, isBc, &frame[6], &frame[ETH_HEADER_LEN], len);
    }
    else
    {
      s_stats.rxErrors++;
    }
  }
  else
  {
    s_stats.rxErrors++;                               /* frame loi hoac dai hon 1 buffer: bo */
  }

  /* Tra descriptor cho DMA */
  __DMB();
  d->Des0 = ETH_STM32_RDES0_OWN;
  __DMB();
  s_rxIdx = (s_rxIdx + 1U) % ETH_RX_BUF_TOTAL;
  if ((ETH->DMASR & ETH_DMASR_RBUS) != 0U)
  {
    ETH->DMASR = ETH_DMASR_RBUS;                       /* DMA da tam dung vi het descriptor */
  }
  ETH->DMARPDR = 0U;                                  /* poll demand: danh thuc DMA nhan */

  /* Con frame nua dang cho? */
  if ((s_rxDesc[s_rxIdx].Des0 & ETH_STM32_RDES0_OWN) == 0U)
  {
    *RxStatusPtr = ETH_RECEIVED_MORE_DATA_AVAILABLE;
  }
  else
  {
    *RxStatusPtr = ETH_RECEIVED;
  }
}

void Eth_MainFunction(void)
{
  uint32 mfbo;
  uint32 sr;

  if (s_state != ETH_STATE_INIT)
  {
    return;
  }

  /* DMAMFBOCR tu xoa khi doc: cong don */
  mfbo = ETH->DMAMFBOCR;
  s_stats.rxMissed   += mfbo & ETH_DMAMFBOCR_MFC;
  s_stats.rxOverflow += (mfbo & ETH_DMAMFBOCR_MFA) >> 17;

  sr = ETH->DMASR;
  if ((sr & ETH_DMASR_FBES) != 0U)
  {
    s_stats.fatalBusError++;                          /* DMA dung han: can Eth_Init lai */
    ETH->DMASR = ETH_DMASR_FBES | ETH_DMASR_AIS;
  }
  if ((s_mode == ETH_MODE_ACTIVE) && ((sr & ETH_DMASR_RBUS) != 0U) &&
      ((s_rxDesc[s_rxIdx].Des0 & ETH_STM32_RDES0_OWN) != 0U))
  {
    /* DMA dang treo vi tung het descriptor, nay da co descriptor trong: danh thuc */
    s_stats.rbusRecover++;
    ETH->DMASR = ETH_DMASR_RBUS | ETH_DMASR_AIS;
    ETH->DMARPDR = 0U;
  }
}

#if (ETH_VERSION_INFO_API == STD_ON)
void Eth_GetVersionInfo(Std_VersionInfoType *VersionInfoPtr)
{
  if (VersionInfoPtr == NULL_PTR)
  {
    Eth_DetError();
    return;
  }
  VersionInfoPtr->vendorID = ETH_VENDOR_ID;
  VersionInfoPtr->moduleID = ETH_MODULE_ID;
  VersionInfoPtr->sw_major_version = ETH_SW_MAJOR_VERSION;
  VersionInfoPtr->sw_minor_version = ETH_SW_MINOR_VERSION;
  VersionInfoPtr->sw_patch_version = ETH_SW_PATCH_VERSION;
}
#endif

/* ------------------------------------------------------------------ */
/* API rieng                                                           */
/* ------------------------------------------------------------------ */

Std_ReturnType Eth_Stm32_SetSpeedDuplex(uint8 CtrlIdx, EthTrcv_BaudRateType BaudRate,
                                        EthTrcv_DuplexModeType DuplexMode)
{
  uint32 maccr;
  uint32 run;

  if (!ETH_CHECK_CTRL(CtrlIdx) || (BaudRate == ETHTRCV_BAUD_RATE_1000MBIT))
  {
    Eth_DetError();                                   /* F407 chi co 10/100 */
    return E_NOT_OK;
  }

  maccr = ETH->MACCR;
  run = maccr & (ETH_MACCR_TE | ETH_MACCR_RE);
  if (run != 0U)
  {
    Eth_WriteMaccr(maccr & ~(ETH_MACCR_TE | ETH_MACCR_RE));   /* tam dung MAC khi doi */
  }

  maccr &= ~(ETH_MACCR_FES | ETH_MACCR_DM | ETH_MACCR_TE | ETH_MACCR_RE);
  if (BaudRate == ETHTRCV_BAUD_RATE_100MBIT)   { maccr |= ETH_MACCR_FES; }
  if (DuplexMode == ETHTRCV_DUPLEX_MODE_FULL)  { maccr |= ETH_MACCR_DM; }
  Eth_WriteMaccr(maccr);

  if (run != 0U)
  {
    Eth_WriteMaccr(maccr | run);
  }
  return E_OK;
}

void Eth_Stm32_GetStats(uint8 CtrlIdx, Eth_Stm32_StatsType *StatsPtr)
{
  if ((CtrlIdx >= ETH_MAX_CTRLS_SUPPORTED) || (StatsPtr == NULL_PTR))
  {
    return;
  }
  *StatsPtr = s_stats;
}

const Eth_Stm32_DescType *Eth_Stm32_GetRxDescRing(uint8 CtrlIdx)
{
  return (CtrlIdx < ETH_MAX_CTRLS_SUPPORTED) ? s_rxDesc : NULL_PTR;
}

const Eth_Stm32_DescType *Eth_Stm32_GetTxDescRing(uint8 CtrlIdx)
{
  return (CtrlIdx < ETH_MAX_CTRLS_SUPPORTED) ? s_txDesc : NULL_PTR;
}
