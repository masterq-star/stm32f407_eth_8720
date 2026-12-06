/*
 * l16_nmtsyn.c - Bai 16: UdpNm va dong ho PTP phan cung cua STM32F407 (nen tang cua EthTSyn / gPTP).
 * Ly thuyet: docs/lesson16-udpnm-tsyn.html, muc 10 la bai tap.
 *
 * ===== Phan 1: UdpNm thu nho =====
 * May trang thai giong UdpNm (AUTOSAR): Bus-Sleep, Prepare Bus-Sleep, Network Mode
 * (Repeat Message / Normal Operation / Ready Sleep). NM PDU 8 byte gui broadcast
 * 255.255.255.255, cong UDP 30016 (cong do bai nay chon, chuan khong co cong co dinh).
 *   byte 0 = Source Node Identifier (board = 0x10)
 *   byte 1 = Control Bit Vector: bit0 Repeat Message Request, bit4 Active Wakeup
 *   byte 2..7 = user data. Quy uoc RIENG cua bai: byte2 = trang thai NM, byte3 = co request,
 *               byte4..5 = so thu tu PDU (de tool PC in ra trang thai board).
 * PC chay tools/lesson16_udpnm_node.py lam mot node NM khac.
 *
 * ===== Phan 2: dong ho PTP (IEEE 1588 system time) =====
 * Bat bo dem thoi gian PTP trong MAC, fine update: SSIR = 20 ns, addend = 2^32 * 50 MHz / HCLK.
 * KHONG doi che do descriptor. Cong UDP 30017 cho tools/lesson16_timesync.py (do offset/delay
 * bang timestamp, buoc chinh thoi gian, chinh toc do).
 *
 * Bien xem trong Live Expressions:
 *   l16_nm_state        : 1 BUS_SLEEP, 2 PREPARE_BUS_SLEEP, 3 READY_SLEEP, 4 NORMAL_OPERATION, 5 REPEAT_MESSAGE
 *                         (cung gia tri voi Nm_StateType)
 *   l16_nm_requested    : 1 = node nay dang "can mang" (NetworkRequest)
 *   l16_t_timeout, l16_t_repeat, l16_t_wait, l16_t_msg : thoi gian con lai (ms) cua tung timer
 *   l16_nm_tx, l16_nm_rx: so NM PDU da gui / da nhan (cua node khac)
 *   l16_last_rx_nid, l16_last_rx_cbv, l16_last_rx_pdu[8] : NM PDU nhan gan nhat
 *   l16_start_ind       : so lan "Nm_NetworkStartIndication" (nhan PDU luc dang Bus-Sleep)
 *   l16_timeout_err     : so lan NM-Timeout het han trong Repeat Message / Normal Operation
 *   l16_auto_passive    : 1 = tu goi PassiveStartUp khi co StartIndication (vai tro cua ComM)
 *   l16_cfg_*           : cac thoi gian cau hinh (ms), sua duoc khi dang chay
 *   l16_ptp_sec, l16_ptp_ns  : thoi gian PTP doc tu PTPTSHR / PTPTSLR
 *   l16_ptp_addend, l16_ptp_addend_base : addend dang dung / addend danh dinh
 *   l16_ppb_set         : toc do muon chinh (phan ty, 1000 ppb = 1 ppm), ap dung bang l16_cmd = 11
 *   l16_ppb_applied     : toc do da ap dung
 *   l16_rate_meas_ppb   : toc do do duoc cua dong PTP so voi bo dem chu ky CPU (DWT->CYCCNT)
 *   l16_rate_meas_s     : so giay da do (do cang lau cang chinh xac)
 *   l16_step_ns         : buoc nhay thoi gian (ns, co dau), ap dung bang l16_cmd = 12
 *   l16_hw_rxts         : 1 = MAC chup timestamp moi frame nhan (PTPTSCR.TSSARFE)
 *   l16_ts_req          : so yeu cau tu lesson16_timesync.py
 *   l16_ts_t2_sec, l16_ts_t2_ns : timestamp luc nhan yeu cau gan nhat
 *   l16_ts_lat_ns       : (chi khi l16_hw_rxts = 1) thoi gian tu luc frame vao MAC toi luc code doc dong ho
 *   l16_ptp_tscr        : gia tri tho PTPTSCR
 *
 * l16_cmd (ghi so, tu ve 0 khi xong):
 *   1 = UdpNm_NetworkRequest      2 = UdpNm_NetworkRelease
 *   3 = UdpNm_PassiveStartUp      4 = UdpNm_RepeatMessageRequest
 *   10 = khoi tao lai dong PTP (thoi gian = 0, toc do danh dinh)
 *   11 = ap dung l16_ppb_set (fine correction qua PTPTSAR)
 *   12 = nhay thoi gian l16_step_ns (coarse correction)
 *   13 = bat timestamp phan cung cho moi frame nhan    14 = tat
 *   15 = do lai toc do (reset l16_rate_meas_*)
 */
#include "l16_nmtsyn.h"
#include "main.h"
#include "lwip/udp.h"
#include "lwip/pbuf.h"
#include "lwip/ip_addr.h"
#include <string.h>

extern ETH_HandleTypeDef heth;

/* ------------------------------------------------------------------ */
/* Cau hinh                                                           */
/* ------------------------------------------------------------------ */
#define L16_NM_PORT          30016U
#define L16_TS_PORT          30017U
#define L16_NM_PDU_LEN       8U

#define NM_CBV_REPEAT_MSG    0x01U   /* bit 0: Repeat Message Request */
#define NM_CBV_ACTIVE_WAKEUP 0x10U   /* bit 4: Active Wakeup */

/* Gia tri giong Nm_StateType trong AUTOSAR */
#define NM_STATE_BUS_SLEEP          1U
#define NM_STATE_PREPARE_BUS_SLEEP  2U
#define NM_STATE_READY_SLEEP        3U
#define NM_STATE_NORMAL_OPERATION   4U
#define NM_STATE_REPEAT_MESSAGE     5U

#define PTP_SSINC_NS         20U          /* moi lan accumulator tran, sub-second + 20 ns */
#define PTP_UPDATE_HZ        50000000ULL  /* tan so tran mong muon: 1 / 20 ns */
#define PTP_MAX_PPB          500000       /* gioi han +-500 ppm */
#define PTP_WAIT_LOOPS       100000U

/* ------------------------------------------------------------------ */
/* Bien quan sat (Live Expressions)                                   */
/* ------------------------------------------------------------------ */
volatile uint32_t l16_cmd = 0;

volatile uint32_t l16_node_id = 0x10;
volatile uint32_t l16_cfg_msg_cycle_ms  = 1000;  /* UdpNmMsgCycleTime */
volatile uint32_t l16_cfg_timeout_ms    = 3000;  /* UdpNmTimeoutTime */
volatile uint32_t l16_cfg_repeat_ms     = 3000;  /* UdpNmRepeatMessageTime */
volatile uint32_t l16_cfg_wait_sleep_ms = 2000;  /* UdpNmWaitBusSleepTime */
volatile uint32_t l16_auto_passive = 1;

volatile uint32_t l16_nm_state = NM_STATE_BUS_SLEEP;
volatile uint32_t l16_nm_requested = 0;
volatile uint32_t l16_t_timeout = 0, l16_t_repeat = 0, l16_t_wait = 0, l16_t_msg = 0;
volatile uint32_t l16_nm_tx = 0, l16_nm_rx = 0, l16_nm_tx_err = 0;
volatile uint32_t l16_last_rx_nid = 0, l16_last_rx_cbv = 0;
volatile uint8_t  l16_last_rx_pdu[L16_NM_PDU_LEN];
volatile uint32_t l16_start_ind = 0, l16_timeout_err = 0;

volatile uint32_t l16_ptp_ok = 0;
volatile uint32_t l16_ptp_sec = 0, l16_ptp_ns = 0;
volatile uint32_t l16_ptp_addend = 0, l16_ptp_addend_base = 0;
volatile uint32_t l16_ptp_tscr = 0;
volatile int32_t  l16_ppb_set = 0, l16_ppb_applied = 0;
volatile int32_t  l16_rate_meas_ppb = 0;
volatile uint32_t l16_rate_meas_s = 0;
volatile int32_t  l16_step_ns = 0;
volatile uint32_t l16_hw_rxts = 0;
volatile uint32_t l16_ts_req = 0;
volatile uint32_t l16_ts_t2_sec = 0, l16_ts_t2_ns = 0;
volatile int32_t  l16_ts_lat_ns = 0;

/* ------------------------------------------------------------------ */
static struct udp_pcb *s_nmPcb = NULL;
static struct udp_pcb *s_tsPcb = NULL;
static uint32_t s_lastTick = 0;
static uint8_t  s_cbvTx = 0;          /* CBV se gui trong PDU cua minh */
static uint16_t s_nmSeq = 0;

static uint32_t s_measTick = 0, s_measLastCyc = 0;
static uint64_t s_measCycAcc = 0, s_measStartNs = 0;

/* ===================== BAI 16.5: viet ham nay ===================== */

/*
 * Tra ve addend de dong PTP chay nhanh (ppb > 0) hoac cham (ppb < 0) di ppb phan ty.
 * Tan so tran cua accumulator ti le thuan voi addend, nen:
 *     addend_moi = base * (1 + ppb / 1e9)
 * Vi du base = 1278264076, ppb = +50000 (50 ppm) -> 1278327989.
 */
static uint32_t L16_AddendForPpb(uint32_t base, int32_t ppb)
{
  /* TODO: tinh bang so nguyen 64 bit (int64_t) de khong tran va khong can float */
  (void)ppb;
  return base;
}

/* ================================================================== */

static void Put32(uint8_t *b, uint32_t v)
{
  b[0] = (uint8_t)(v >> 24); b[1] = (uint8_t)(v >> 16); b[2] = (uint8_t)(v >> 8); b[3] = (uint8_t)v;
}

static uint32_t Get32(const uint8_t *b)
{
  return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | (uint32_t)b[3];
}

/* ================================================================== */
/* Phan 2: dong ho PTP                                                */
/* ================================================================== */

static uint32_t Ptp_WaitClear(uint32_t mask)
{
  for (uint32_t i = 0; i < PTP_WAIT_LOOPS; i++)
  {
    if ((ETH->PTPTSCR & mask) == 0U) return 1U;
  }
  return 0U;
}

/* Doc thoi gian PTP mot cach nhat quan (giay co the nhay giua 2 lan doc) */
static uint64_t Ptp_NowNs(uint32_t *sec, uint32_t *ns)
{
  uint32_t s1 = ETH->PTPTSHR;
  uint32_t n  = ETH->PTPTSLR & ETH_PTPTSLR_STSS;
  uint32_t s2 = ETH->PTPTSHR;
  if (s2 != s1)
  {
    n = ETH->PTPTSLR & ETH_PTPTSLR_STSS;
    s1 = s2;
  }
  if (sec != NULL) *sec = s1;
  if (ns != NULL)  *ns = n;
  return (uint64_t)s1 * 1000000000ULL + n;
}

static void Ptp_ResetMeasure(void)
{
  uint32_t prim = __get_PRIMASK();
  __disable_irq();
  s_measLastCyc = DWT->CYCCNT;
  s_measStartNs = Ptp_NowNs(NULL, NULL);
  if (prim == 0U) __enable_irq();
  s_measCycAcc = 0;
  s_measTick = HAL_GetTick();
  l16_rate_meas_ppb = 0;
  l16_rate_meas_s = 0;
}

/* Ghi thoi gian tuyet doi vao dong PTP (TSSTI: khoi tao lai tu PTPTSHUR/PTPTSLUR) */
static uint32_t Ptp_SetTimeNs(uint64_t t)
{
  if (!Ptp_WaitClear(ETH_PTPTSCR_TSSTI | ETH_PTPTSCR_TSSTU)) return 0U;
  ETH->PTPTSHUR = (uint32_t)(t / 1000000000ULL);
  ETH->PTPTSLUR = (uint32_t)(t % 1000000000ULL);    /* bit 31 = 0: so duong */
  ETH->PTPTSCR |= ETH_PTPTSCR_TSSTI;
  return Ptp_WaitClear(ETH_PTPTSCR_TSSTI);
}

/* Nhay thoi gian them offset ns (co dau). Sai so vai micro giay do doc-roi-ghi. */
static uint32_t Ptp_StepNs(int64_t offset)
{
  int64_t t = (int64_t)Ptp_NowNs(NULL, NULL) + offset;
  if (t < 0) t = 0;
  uint32_t ok = Ptp_SetTimeNs((uint64_t)t);
  Ptp_ResetMeasure();
  return ok;
}

/* Fine correction: doi addend, phan cung nap gia tri moi khi set TSARU */
static uint32_t Ptp_SetPpb(int32_t ppb)
{
  if (ppb > PTP_MAX_PPB) ppb = PTP_MAX_PPB;
  if (ppb < -PTP_MAX_PPB) ppb = -PTP_MAX_PPB;
  uint32_t addend = L16_AddendForPpb(l16_ptp_addend_base, ppb);
  if (!Ptp_WaitClear(ETH_PTPTSCR_TSARU)) return 0U;
  ETH->PTPTSAR = addend;
  ETH->PTPTSCR |= ETH_PTPTSCR_TSARU;
  uint32_t ok = Ptp_WaitClear(ETH_PTPTSCR_TSARU);
  l16_ptp_addend = ETH->PTPTSAR;
  l16_ppb_applied = ppb;
  Ptp_ResetMeasure();
  return ok;
}

static void Ptp_SetRxTimestampAll(uint32_t on)
{
  if (on) ETH->PTPTSCR |= ETH_PTPTSCR_TSSARFE;
  else    ETH->PTPTSCR &= ~ETH_PTPTSCR_TSSARFE;
  l16_hw_rxts = (ETH->PTPTSCR & ETH_PTPTSCR_TSSARFE) ? 1U : 0U;
}

/* Trinh tu khoi tao theo RM0090 (muc "System time correction methods") */
static void Ptp_Init(void)
{
  __HAL_RCC_ETHMACPTP_CLK_ENABLE();

  /* Bo dem chu ky CPU de doi chieu toc do */
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

  ETH->MACIMR |= ETH_MACIMR_TSTIM;                       /* 1. che ngat timestamp trigger */
  ETH->PTPTSCR |= ETH_PTPTSCR_TSE | ETH_PTPTSCR_TSSSR;   /* 2. bat timestamp, sub-second dem theo ns (digital rollover) */
  ETH->PTPSSIR = PTP_SSINC_NS;                           /* 3. moi lan cap nhat cong 20 ns */

  uint32_t hclk = HAL_RCC_GetHCLKFreq();                 /* 168 MHz: PTP chay bang HCLK */
  l16_ptp_addend_base = (uint32_t)((PTP_UPDATE_HZ << 32) / hclk);   /* 4. 2^32 * 50 MHz / 168 MHz */
  (void)Ptp_WaitClear(ETH_PTPTSCR_TSARU);
  ETH->PTPTSAR = l16_ptp_addend_base;
  ETH->PTPTSCR |= ETH_PTPTSCR_TSARU;
  uint32_t ok = Ptp_WaitClear(ETH_PTPTSCR_TSARU);

  ETH->PTPTSCR |= ETH_PTPTSCR_TSFCU;                     /* 5. fine update */
  ok &= Ptp_SetTimeNs(0);                                /* 6-7. PTPTSHUR/PTPTSLUR = 0, TSSTI */

  l16_ptp_addend = ETH->PTPTSAR;
  l16_ppb_applied = 0;
  l16_ppb_set = 0;
  Ptp_SetRxTimestampAll(0);
  l16_ptp_ok = ok;
  Ptp_ResetMeasure();
}

/* Moi giay: so thoi gian PTP voi so chu ky CPU (cung mot thach anh -> chi thay phan addend) */
static void Ptp_Measure(void)
{
  if ((HAL_GetTick() - s_measTick) < 1000U) return;
  s_measTick += 1000U;

  uint32_t prim = __get_PRIMASK();
  __disable_irq();
  uint32_t cyc = DWT->CYCCNT;
  uint64_t now = Ptp_NowNs(NULL, NULL);
  if (prim == 0U) __enable_irq();

  s_measCycAcc += (uint32_t)(cyc - s_measLastCyc);       /* tran 32 bit sau ~25 s, cong don moi giay */
  s_measLastCyc = cyc;

  double expected = (double)s_measCycAcc * 1e9 / (double)HAL_RCC_GetHCLKFreq();
  double elapsed  = (double)(now - s_measStartNs);
  if (expected > 0.0)
  {
    l16_rate_meas_ppb = (int32_t)((elapsed - expected) * 1e9 / expected);
  }
  l16_rate_meas_s++;
}

/* ---- UDP 30017: dich vu thoi gian cho lesson16_timesync.py ----
 * 'Q' seq(4)        -> 'q' seq(4) t2_s(4) t2_ns(4) hw(1) t3_s(4) t3_ns(4)   (22 byte, big-endian)
 * 'S' offset_ns(8)  -> 's' ok(1)       nhay thoi gian
 * 'R' ppb(4)        -> 'r' ppb(4) addend(4)
 */
static void Ts_Recv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
  uint32_t t2s, t2n;
  uint8_t  hw = 0;
  uint8_t  req[9];
  uint8_t  rsp[22];
  u16_t    rlen = 0;

  /* t2: lay cang som cang tot */
  (void)Ptp_NowNs(&t2s, &t2n);
  if (l16_hw_rxts)
  {
    /* HAL_ETH_ReadData() luon chep DESC7/DESC6 cua descriptor cuoi vao day (descriptor enhanced) */
    uint32_t hs = heth.RxDescList.TimeStamp.TimeStampHigh;
    uint32_t hn = heth.RxDescList.TimeStamp.TimeStampLow & ETH_PTPTSLR_STSS;
    l16_ts_lat_ns = (int32_t)(((int64_t)t2s - hs) * 1000000000LL + ((int64_t)t2n - hn));
    t2s = hs; t2n = hn; hw = 1;
  }

  u16_t n = pbuf_copy_partial(p, req, sizeof(req), 0);
  pbuf_free(p);
  if (n < 1U) return;

  l16_ts_req++;
  l16_ts_t2_sec = t2s; l16_ts_t2_ns = t2n;

  if (req[0] == 'Q' && n >= 5U)
  {
    rsp[0] = 'q';
    memcpy(&rsp[1], &req[1], 4);
    Put32(&rsp[5], t2s); Put32(&rsp[9], t2n);
    rsp[13] = hw;
    rlen = 22;
  }
  else if (req[0] == 'S' && n >= 9U)
  {
    uint64_t u = ((uint64_t)Get32(&req[1]) << 32) | Get32(&req[5]);
    rsp[0] = 's';
    rsp[1] = (uint8_t)Ptp_StepNs((int64_t)u);
    rlen = 2;
  }
  else if (req[0] == 'R' && n >= 5U)
  {
    int32_t ppb = (int32_t)Get32(&req[1]);
    (void)Ptp_SetPpb(ppb);
    l16_ppb_set = l16_ppb_applied;
    rsp[0] = 'r';
    Put32(&rsp[1], (uint32_t)l16_ppb_applied);
    Put32(&rsp[5], l16_ptp_addend);
    rlen = 9;
  }
  if (rlen == 0U) return;

  struct pbuf *q = pbuf_alloc(PBUF_TRANSPORT, rlen, PBUF_RAM);
  if (q == NULL) return;
  if (rsp[0] == 'q')
  {
    uint32_t t3s, t3n;
    (void)Ptp_NowNs(&t3s, &t3n);          /* t3 phan mem: doc ngay truoc khi gui */
    Put32(&rsp[14], t3s); Put32(&rsp[18], t3n);
  }
  pbuf_take(q, rsp, rlen);
  udp_sendto(pcb, q, addr, port);
  pbuf_free(q);
}

/* ================================================================== */
/* Phan 1: UdpNm thu nho                                              */
/* ================================================================== */

static void Nm_EnterNetworkMode(void)
{
  l16_nm_state  = NM_STATE_REPEAT_MESSAGE;
  l16_t_repeat  = l16_cfg_repeat_ms;
  l16_t_timeout = l16_cfg_timeout_ms;
  l16_t_msg     = 0;               /* gui PDU dau tien ngay */
  l16_t_wait    = 0;
}

static void Nm_LeaveRepeatMessage(void)
{
  s_cbvTx &= (uint8_t)~NM_CBV_REPEAT_MSG;
  if (l16_nm_requested)
  {
    l16_nm_state = NM_STATE_NORMAL_OPERATION;
  }
  else
  {
    l16_nm_state = NM_STATE_READY_SLEEP;   /* ngung gui, cho node khac im lang */
  }
}

static void Nm_NetworkRequest(void)
{
  l16_nm_requested = 1;
  switch (l16_nm_state)
  {
    case NM_STATE_BUS_SLEEP:
    case NM_STATE_PREPARE_BUS_SLEEP:
      s_cbvTx |= NM_CBV_ACTIVE_WAKEUP;      /* chinh node nay danh thuc mang */
      Nm_EnterNetworkMode();
      break;
    case NM_STATE_READY_SLEEP:
      l16_nm_state = NM_STATE_NORMAL_OPERATION;
      l16_t_msg = 0;
      break;
    default:
      break;
  }
}

static void Nm_NetworkRelease(void)
{
  l16_nm_requested = 0;
  if (l16_nm_state == NM_STATE_NORMAL_OPERATION)
  {
    l16_nm_state = NM_STATE_READY_SLEEP;
  }
}

static void Nm_PassiveStartUp(void)
{
  if (l16_nm_state == NM_STATE_BUS_SLEEP || l16_nm_state == NM_STATE_PREPARE_BUS_SLEEP)
  {
    Nm_EnterNetworkMode();
  }
}

static void Nm_RepeatMessageRequest(void)
{
  if (l16_nm_state == NM_STATE_NORMAL_OPERATION || l16_nm_state == NM_STATE_READY_SLEEP)
  {
    s_cbvTx |= NM_CBV_REPEAT_MSG;           /* bao cac node khac cung vao Repeat Message */
    l16_nm_state = NM_STATE_REPEAT_MESSAGE;
    l16_t_repeat = l16_cfg_repeat_ms;
    l16_t_msg = 0;
  }
}

static void Nm_Transmit(void)
{
  uint8_t pdu[L16_NM_PDU_LEN] = { 0 };
  pdu[0] = (uint8_t)l16_node_id;
  pdu[1] = s_cbvTx;
  pdu[2] = (uint8_t)l16_nm_state;
  pdu[3] = (uint8_t)l16_nm_requested;
  pdu[4] = (uint8_t)(s_nmSeq >> 8);
  pdu[5] = (uint8_t)s_nmSeq;

  struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, L16_NM_PDU_LEN, PBUF_RAM);
  if (p == NULL) { l16_nm_tx_err++; return; }
  pbuf_take(p, pdu, L16_NM_PDU_LEN);
  if (udp_sendto(s_nmPcb, p, IP_ADDR_BROADCAST, L16_NM_PORT) == ERR_OK)
  {
    l16_nm_tx++;
    s_nmSeq++;
    l16_t_timeout = l16_cfg_timeout_ms;    /* gui thanh cong cung khoi dong lai NM-Timeout */
  }
  else
  {
    l16_nm_tx_err++;                      /* vi du chua co IP / chua co link */
  }
  pbuf_free(p);
}

static void Nm_Recv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
  uint8_t pdu[L16_NM_PDU_LEN] = { 0 };
  u16_t n = pbuf_copy_partial(p, pdu, sizeof(pdu), 0);
  pbuf_free(p);
  if (n < 2U) return;                              /* toi thieu NID + CBV */
  if (pdu[0] == (uint8_t)l16_node_id) return;      /* PDU cua chinh minh */

  l16_nm_rx++;
  l16_last_rx_nid = pdu[0];
  l16_last_rx_cbv = pdu[1];
  for (uint32_t i = 0; i < L16_NM_PDU_LEN; i++) l16_last_rx_pdu[i] = pdu[i];

  switch (l16_nm_state)
  {
    case NM_STATE_BUS_SLEEP:
      /* UdpNm chi bao len (Nm_NetworkStartIndication); ComM quyet dinh co thuc day hay khong */
      l16_start_ind++;
      if (l16_auto_passive) Nm_PassiveStartUp();
      break;
    case NM_STATE_PREPARE_BUS_SLEEP:
      Nm_EnterNetworkMode();                       /* co node van can mang: quay lai Network Mode */
      break;
    default:                                       /* Network Mode */
      l16_t_timeout = l16_cfg_timeout_ms;          /* moi PDU nhan duoc: khoi dong lai NM-Timeout */
      if ((pdu[1] & NM_CBV_REPEAT_MSG) &&
          (l16_nm_state == NM_STATE_NORMAL_OPERATION || l16_nm_state == NM_STATE_READY_SLEEP))
      {
        l16_nm_state = NM_STATE_REPEAT_MESSAGE;
        l16_t_repeat = l16_cfg_repeat_ms;
        l16_t_msg = 0;
      }
      break;
  }
}

static uint32_t TimerDown(volatile uint32_t *t, uint32_t dt)
{
  if (*t > dt) { *t -= dt; return 0U; }
  *t = 0;
  return 1U;   /* het han */
}

static void Nm_Tick(uint32_t dt)
{
  switch (l16_nm_state)
  {
    case NM_STATE_BUS_SLEEP:
      break;

    case NM_STATE_PREPARE_BUS_SLEEP:
      if (TimerDown(&l16_t_wait, dt))
      {
        l16_nm_state = NM_STATE_BUS_SLEEP;
      }
      break;

    default:                                       /* Network Mode */
      if (TimerDown(&l16_t_timeout, dt))
      {
        if (l16_nm_state == NM_STATE_READY_SLEEP)
        {
          l16_nm_state = NM_STATE_PREPARE_BUS_SLEEP;
          l16_t_wait = l16_cfg_wait_sleep_ms;
          s_cbvTx = 0;                             /* roi Network Mode: xoa Active Wakeup */
          break;
        }
        l16_timeout_err++;                         /* Repeat/Normal: bao loi, khoi dong lai */
        l16_t_timeout = l16_cfg_timeout_ms;
      }
      if (l16_nm_state == NM_STATE_REPEAT_MESSAGE && TimerDown(&l16_t_repeat, dt))
      {
        Nm_LeaveRepeatMessage();
      }
      if (l16_nm_state == NM_STATE_REPEAT_MESSAGE || l16_nm_state == NM_STATE_NORMAL_OPERATION)
      {
        if (TimerDown(&l16_t_msg, dt))
        {
          Nm_Transmit();
          l16_t_msg = l16_cfg_msg_cycle_ms;
        }
      }
      else
      {
        l16_t_msg = 0;                             /* Ready Sleep: khong gui */
      }
      break;
  }
}

/* ================================================================== */

static void L16_HandleCmd(void)
{
  uint32_t cmd = l16_cmd;
  if (cmd == 0U) return;
  switch (cmd)
  {
    case 1:  Nm_NetworkRequest(); break;
    case 2:  Nm_NetworkRelease(); break;
    case 3:  Nm_PassiveStartUp(); break;
    case 4:  Nm_RepeatMessageRequest(); break;
    case 10: Ptp_Init(); break;
    case 11: (void)Ptp_SetPpb(l16_ppb_set); break;
    case 12: (void)Ptp_StepNs((int64_t)l16_step_ns); break;
    case 13: Ptp_SetRxTimestampAll(1); break;
    case 14: Ptp_SetRxTimestampAll(0); break;
    case 15: Ptp_ResetMeasure(); break;
    default: break;
  }
  l16_cmd = 0;
}

void L16_Init(void)
{
  Ptp_Init();

  s_nmPcb = udp_new();
  if (s_nmPcb != NULL)
  {
    udp_bind(s_nmPcb, IP_ANY_TYPE, L16_NM_PORT);
    udp_recv(s_nmPcb, Nm_Recv, NULL);
  }
  s_tsPcb = udp_new();
  if (s_tsPcb != NULL)
  {
    udp_bind(s_tsPcb, IP_ANY_TYPE, L16_TS_PORT);
    udp_recv(s_tsPcb, Ts_Recv, NULL);
  }

  l16_nm_state = NM_STATE_BUS_SLEEP;
  l16_nm_requested = 0;
  s_cbvTx = 0;
  s_lastTick = HAL_GetTick();
}

void L16_MainFunction(void)
{
  L16_HandleCmd();

  uint32_t now = HAL_GetTick();
  uint32_t dt = now - s_lastTick;
  if (dt > 0U)
  {
    s_lastTick = now;
    Nm_Tick(dt);
  }

  uint32_t s, ns;
  (void)Ptp_NowNs(&s, &ns);
  l16_ptp_sec = s;
  l16_ptp_ns = ns;
  l16_ptp_tscr = ETH->PTPTSCR;
  Ptp_Measure();
}
