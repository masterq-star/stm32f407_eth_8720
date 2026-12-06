/*
 * l09_ethtrcv.c - Bai 09: EthTrcv tu viet cho LAN8720A thay cho driver BSP lan8742.
 * Ly thuyet: docs/lesson09-ethtrcv.html, muc 8 la bai tap.
 *
 * L09_Init gianh khoi ETH giong bai 8 (lwIP dung, HAL_ETH_Stop, Eth_Init), them EthTrcv_Init.
 * L09_MainFunction dong vai "EthIf_MainFunctionState + EthSM" thu nho: moi 100 ms hoi
 * EthTrcv_GetLinkState; khi link len thi hoi EthTrcv_GetBaudRate / GetDuplexMode va goi
 * Eth_Stm32_SetSpeedDuplex (API rieng) de MAC chay cung toc do voi PHY.
 *
 * Bien xem trong Live Expressions:
 *   l09_init_eth, l09_init_trcv : 1 = Eth_Init / EthTrcv_Init thanh cong
 *   l09_phy_id1, l09_phy_id2    : ID PHY doc qua EthIf_ReadMii (LAN8720A: 0x0007 / 0xC0Fx)
 *   l09_link                    : 0 = ETHTRCV_LINK_STATE_DOWN, 1 = ACTIVE
 *   l09_baud                    : 0 = 10 Mbit, 1 = 100 Mbit, 0xFF = chua biet (link down / AN chua xong)
 *   l09_duplex                  : 0 = half, 1 = full, 0xFF = chua biet
 *   l09_trcv_mode, l09_eth_mode : 0 = DOWN, 1 = ACTIVE
 *   l09_mac_100m, l09_mac_fd    : doc lai tu MACCR (FES, DM): MAC dang chay the nao
 *   l09_mismatch                : 1 = toc do/duplex MAC khac PHY (link dang len)
 *   l09_auto_follow             : 1 = tu doi MAC theo PHY khi link len (mac dinh)
 *   l09_link_changes, l09_mac_reconfigs : so lan link doi / so lan goi Eth_Stm32_SetSpeedDuplex
 *   l09_an_ms                   : thoi gian tu lenh (1, 3, 4, 5) toi luc link len lai (ms)
 *   l09_rx_frames, l09_rx_fps   : frame nhan duoc qua Eth_Receive (tong / moi giay)
 *   l09_rx_errors               : frame loi driver bo (Eth_Stm32_GetStats().rxErrors)
 *   l09_bcr, l09_bsr, l09_physcsr, l09_anar, l09_anlpar : thanh ghi PHY (Hex)
 *   l09_dec_ok, l09_dec_bad     : bai 9.4 - so sanh L09_DecodePhyscsr voi EthTrcv
 *
 * l09_cmd (ghi so, tu ve 0 khi xong):
 *   1 = EthTrcv_StartAutoNegotiation
 *   2 = xuong DOWN: Eth_SetControllerMode(DOWN) roi EthTrcv_SetTransceiverMode(DOWN) (PHY power down)
 *   3 = len ACTIVE: EthTrcv_SetTransceiverMode(ACTIVE) roi Eth_SetControllerMode(ACTIVE)
 *   4 = chi quang ba 10 Mbit (ANAR = 0x0061) + khoi dong lai AN  -> link len lai o 10 Mbit
 *   5 = khoi phuc ANAR luc dau + khoi dong lai AN                 -> link len lai o 100 Mbit
 *   6 = thi nghiem: tat auto_follow va ep MAC sai toc do so voi PHY
 *   7 = bat lai auto_follow va dong bo MAC ngay
 *   9 = xoa bo dem
 */
#include "l09_ethtrcv.h"
#include "app_main.h"
#include "main.h"
#include "Eth.h"
#include "EthTrcv.h"
#include "EthIf.h"

#define L09_CTRL   EthConf_EthCtrlConfig_EthCtrl0
#define L09_TRCV   EthTrcvConf_EthTrcvConfig_EthTrcv0
#define L09_UNKNOWN 0xFFU

extern ETH_HandleTypeDef heth;
extern const EthTrcv_ConfigType EthTrcv_Config;

volatile uint32_t l09_init_eth = 0, l09_init_trcv = 0;
volatile uint32_t l09_phy_id1 = 0, l09_phy_id2 = 0;
volatile uint32_t l09_link = 0, l09_baud = L09_UNKNOWN, l09_duplex = L09_UNKNOWN;
volatile uint32_t l09_trcv_mode = 0, l09_eth_mode = 0;
volatile uint32_t l09_mac_100m = 0, l09_mac_fd = 0, l09_mismatch = 0;
volatile uint32_t l09_auto_follow = 1;
volatile uint32_t l09_link_changes = 0, l09_mac_reconfigs = 0;
volatile uint32_t l09_an_ms = 0;
volatile uint32_t l09_rx_frames = 0, l09_rx_fps = 0, l09_rx_errors = 0;
volatile uint32_t l09_bcr = 0, l09_bsr = 0, l09_physcsr = 0, l09_anar = 0, l09_anlpar = 0;
volatile uint32_t l09_dec_ok = 0, l09_dec_bad = 0;
volatile uint32_t l09_cmd = 0;

static EthTrcv_LinkStateType s_lastLink = ETHTRCV_LINK_STATE_DOWN;
static uint8_t  s_needSync = 0;
static uint32_t s_tickLink = 0, s_tickDiag = 0, s_tickRate = 0;
static uint32_t s_tCmd = 0;          /* 0 = khong do */
static uint32_t s_lastRx = 0;
static uint16_t s_anarOrig = 0x01E1U;

/* ===================== BAI 9.4: giai ma PHYSCSR (viec EthTrcv_GetBaudRate lam) ===================== */

/* PHYSCSR (thanh ghi 31 cua LAN8720A): bit 12 = AUTODONE, bit [4:2] = toc do/duplex da chot:
 *   001 = 10 half, 101 = 10 full, 010 = 100 half, 110 = 100 full.
 * Tra E_OK va dien *baud, *dup; tra E_NOT_OK neu auto-negotiation chua xong hoac ma khong hop le. */
static Std_ReturnType L09_DecodePhyscsr(uint16_t physcsr, EthTrcv_BaudRateType *baud, EthTrcv_DuplexModeType *dup)
{
  /* TODO */
  (void)physcsr;
  (void)baud;
  (void)dup;
  return E_NOT_OK;
}

/* ============================================================================================== */

static void L09_RxHook(uint8 CtrlIdx, Eth_FrameType FrameType, boolean IsBroadcast,
                       const uint8 *PhysAddrPtr, const Eth_DataType *DataPtr, uint16 LenByte)
{
  (void)CtrlIdx; (void)FrameType; (void)IsBroadcast; (void)PhysAddrPtr; (void)DataPtr; (void)LenByte;
  l09_rx_frames++;
}

static void L09_SyncMac(EthTrcv_BaudRateType b, EthTrcv_DuplexModeType d)
{
  if (Eth_Stm32_SetSpeedDuplex(L09_CTRL, b, d) == E_OK)
  {
    l09_mac_reconfigs++;
  }
}

/* "EthIf_MainFunctionState" thu nho: theo doi link va dong bo MAC */
static void L09_PollLink(void)
{
  EthTrcv_LinkStateType ls;

  if (EthTrcv_GetLinkState(L09_TRCV, &ls) != E_OK)
  {
    return;
  }
  if (ls != s_lastLink)
  {
    /* Trong AUTOSAR day la luc EthIf goi EthSM_TrcvLinkStateChg(network, ls) (bai 11) */
    s_lastLink = ls;
    l09_link_changes++;
    if (ls == ETHTRCV_LINK_STATE_ACTIVE)
    {
      s_needSync = 1U;
    }
    else
    {
      l09_baud = L09_UNKNOWN;
      l09_duplex = L09_UNKNOWN;
    }
  }
  l09_link = (ls == ETHTRCV_LINK_STATE_ACTIVE) ? 1U : 0U;

  if (s_needSync && ls == ETHTRCV_LINK_STATE_ACTIVE)
  {
    EthTrcv_BaudRateType b;
    EthTrcv_DuplexModeType d;
    if (EthTrcv_GetBaudRate(L09_TRCV, &b) == E_OK && EthTrcv_GetDuplexMode(L09_TRCV, &d) == E_OK)
    {
      l09_baud = (uint32_t)b;
      l09_duplex = (uint32_t)d;
      if (l09_auto_follow) L09_SyncMac(b, d);
      s_needSync = 0U;
      if (s_tCmd != 0U)
      {
        l09_an_ms = HAL_GetTick() - s_tCmd;
        s_tCmd = 0U;
      }

      /* Bai 9.4: so ham cua ban voi EthTrcv (PHYSCSR vua duoc EthTrcv doc, nam trong diag) */
      {
        EthTrcv_Lan8720_DiagType dg;
        EthTrcv_BaudRateType sb = ETHTRCV_BAUD_RATE_1000MBIT;
        EthTrcv_DuplexModeType sd = ETHTRCV_DUPLEX_MODE_HALF;
        EthTrcv_Lan8720_GetDiag(L09_TRCV, &dg);
        if (L09_DecodePhyscsr(dg.lastPhyscsr, &sb, &sd) == E_OK && sb == b && sd == d) l09_dec_ok++;
        else l09_dec_bad++;
      }
    }
  }
}

static void L09_Diag(void)
{
  EthTrcv_Lan8720_DiagType dg;
  EthTrcv_ModeType tm = ETHTRCV_MODE_DOWN;
  Eth_ModeType em = ETH_MODE_DOWN;
  Eth_Stm32_StatsType st;
  uint16_t v = 0;
  uint8_t mii = EthTrcv_Config.TrcvConfig[L09_TRCV].MiiIdx;

  if (EthTrcv_GetTransceiverMode(L09_TRCV, &tm) == E_OK) l09_trcv_mode = (uint32_t)tm;  /* doc BCR */
  if (Eth_GetControllerMode(L09_CTRL, &em) == E_OK) l09_eth_mode = (uint32_t)em;
  EthTrcv_Lan8720_GetDiag(L09_TRCV, &dg);
  l09_bcr = dg.lastBcr;
  l09_bsr = dg.lastBsr;          /* khong doc BSR them lan nua: bit link latched-low */
  /* PHYSCSR, ANAR, ANLPAR khong co API EthTrcv chuan: bai hoc doc thang qua EthIf_ReadMii */
  if (EthIf_ReadMii(L09_CTRL, mii, ETHTRCV_REG_PHYSCSR, &v) == E_OK) l09_physcsr = v;
  if (EthIf_ReadMii(L09_CTRL, mii, ETHTRCV_REG_ANAR, &v) == E_OK) l09_anar = v;
  if (EthIf_ReadMii(L09_CTRL, mii, ETHTRCV_REG_ANLPAR, &v) == E_OK) l09_anlpar = v;

  l09_mac_100m = (ETH->MACCR & ETH_MACCR_FES) ? 1U : 0U;
  l09_mac_fd   = (ETH->MACCR & ETH_MACCR_DM) ? 1U : 0U;
  l09_mismatch = (l09_link && l09_baud != L09_UNKNOWN &&
                  (l09_mac_100m != l09_baud || l09_mac_fd != l09_duplex)) ? 1U : 0U;

  Eth_Stm32_GetStats(L09_CTRL, &st);
  l09_rx_errors = st.rxErrors;
}

static void L09_RestartAnWithAnar(uint16_t anar)
{
  uint8_t mii = EthTrcv_Config.TrcvConfig[L09_TRCV].MiiIdx;
  /* ANAR khong co API EthTrcv chuan: ghi qua EthIf_WriteMii (cong cu thu nghiem) */
  if (EthIf_WriteMii(L09_CTRL, mii, ETHTRCV_REG_ANAR, anar) == E_OK)
  {
    (void)EthTrcv_StartAutoNegotiation(L09_TRCV);
    s_tCmd = HAL_GetTick();
  }
}

void L09_Init(void)
{
  Eth_ModeType em = ETH_MODE_DOWN;
  EthTrcv_ModeType tm = ETHTRCV_MODE_DOWN;
  EthTrcv_Lan8720_DiagType dg;
  uint16_t v = 0;

  App_SetNetworkStackRunning(false);
  (void)HAL_ETH_Stop(&heth);

  Eth_Init(&Eth_Config);                 /* phai co truoc: EthTrcv can Eth_ReadMii */
  EthTrcv_Init(&EthTrcv_Config);
  EthIf_SetTestHooks(L09_RxHook, NULL_PTR);

  EthTrcv_Lan8720_GetDiag(L09_TRCV, &dg);
  l09_phy_id1 = dg.phyId1;
  l09_phy_id2 = dg.phyId2;
  l09_init_trcv = (EthTrcv_GetTransceiverMode(L09_TRCV, &tm) == E_OK) ? 1U : 0U;

  /* Thu tu len ACTIVE giong EthSM: transceiver truoc, controller sau */
  (void)EthTrcv_SetTransceiverMode(L09_TRCV, ETHTRCV_MODE_ACTIVE);
  (void)Eth_SetControllerMode(L09_CTRL, ETH_MODE_ACTIVE);
  l09_init_eth = (Eth_GetControllerMode(L09_CTRL, &em) == E_OK && em == ETH_MODE_ACTIVE) ? 1U : 0U;

  if (EthIf_ReadMii(L09_CTRL, EthTrcv_Config.TrcvConfig[L09_TRCV].MiiIdx, ETHTRCV_REG_ANAR, &v) == E_OK)
  {
    s_anarOrig = v;
  }
  s_lastLink = ETHTRCV_LINK_STATE_DOWN;  /* lan poll dau tien se thay link ACTIVE -> dong bo MAC */
  s_tickLink = s_tickDiag = s_tickRate = HAL_GetTick();
  L09_Diag();
}

void L09_MainFunction(void)
{
  switch (l09_cmd)
  {
    case 1:
      if (EthTrcv_StartAutoNegotiation(L09_TRCV) == E_OK) s_tCmd = HAL_GetTick();
      break;
    case 2:
      /* Thu tu xuong DOWN: controller truoc (de MAC khong mat REF_CLK khi dang chay), transceiver sau */
      (void)Eth_SetControllerMode(L09_CTRL, ETH_MODE_DOWN);
      (void)EthTrcv_SetTransceiverMode(L09_TRCV, ETHTRCV_MODE_DOWN);
      break;
    case 3:
      if (EthTrcv_SetTransceiverMode(L09_TRCV, ETHTRCV_MODE_ACTIVE) == E_OK) s_tCmd = HAL_GetTick();
      (void)Eth_SetControllerMode(L09_CTRL, ETH_MODE_ACTIVE);
      break;
    case 4: L09_RestartAnWithAnar(0x0061U); break;       /* 10FD + 10HD + selector 802.3 */
    case 5: L09_RestartAnWithAnar(s_anarOrig); break;
    case 6:
      l09_auto_follow = 0U;
      if (l09_baud != L09_UNKNOWN)
      {
        /* chon toc do nguoc voi PHY, giu duplex */
        L09_SyncMac(l09_baud == ETHTRCV_BAUD_RATE_100MBIT ? ETHTRCV_BAUD_RATE_10MBIT : ETHTRCV_BAUD_RATE_100MBIT,
                    (EthTrcv_DuplexModeType)l09_duplex);
      }
      break;
    case 7:
      l09_auto_follow = 1U;
      s_needSync = 1U;
      break;
    case 9:
      l09_link_changes = l09_mac_reconfigs = 0;
      l09_rx_frames = 0; s_lastRx = 0;
      l09_dec_ok = l09_dec_bad = 0;
      l09_an_ms = 0;
      break;
    default: break;
  }
  l09_cmd = 0;

  EthIf_MainFunctionRx();
  EthIf_MainFunctionTx();
  Eth_MainFunction();

  if (HAL_GetTick() - s_tickLink >= 100U)
  {
    s_tickLink = HAL_GetTick();
    L09_PollLink();
  }
  if (HAL_GetTick() - s_tickDiag >= 500U)
  {
    s_tickDiag = HAL_GetTick();
    L09_Diag();
  }
  if (HAL_GetTick() - s_tickRate >= 1000U)
  {
    s_tickRate = HAL_GetTick();
    l09_rx_fps = l09_rx_frames - s_lastRx;
    s_lastRx = l09_rx_frames;
  }
}
