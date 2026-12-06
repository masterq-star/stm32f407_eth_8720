/*
 * l13_vlan.c - Bai 13: VLAN 802.1Q va do uu tien (PCP).
 * Ly thuyet: docs/lesson13-vlan.html, muc 8 la bai tap.
 *
 * Y tuong:
 *   - Chen 1 ham vao gnetif.input de nhin MOI frame truoc lwIP. Frame co EtherType 0x8100
 *     (hoac 0x88A8 = Q-in-Q) duoc dem theo VID va PCP, roi bo di (lwIP dang tat
 *     ETHARP_SUPPORT_VLAN nen neu chuyen tiep thi lwIP cung chi bo). Frame khac -> lwIP nhu cu.
 *   - MAC STM32F4 khong tu chen tag khi gui -> phan mem tu dung frame co tag roi gui qua
 *     gnetif.linkoutput (low_level_output -> HAL_ETH_Transmit).
 *   - Khong co switch quan ly / PC ho tro VLAN: dung che do loopback cua MAC (MACCR.LM)
 *     de frame gui ra quay nguoc vao bo nhan cua chinh board.
 *
 * Bien xem trong Live Expressions:
 *   l13_rx_total        : tong so frame di qua ham hook
 *   l13_rx_tagged       : so frame co tag (phan mem thay TPID 0x8100 hoac 0x88A8)
 *   l13_rx_qinq         : trong do, so frame co tag ngoai 0x88A8 (Q-in-Q)
 *   l13_rx_hwflag       : so frame co bit VLAN (bit 10) trong DESC0 cua descriptor Rx
 *   l13_rx_own          : so frame thu cua bai nay (EtherType trong 0x88B5, nguon = MAC board) nhan lai
 *   l13_last_tci        : TCI cua frame co tag gan nhat (xem dang Hex)
 *   l13_last_pcp, l13_last_dei, l13_last_vid, l13_last_inner_type, l13_last_len, l13_last_hwflag
 *   l13_vid_tab[8]      : bang dem theo VID {vid, count}; vid = 0xFFFF la o trong
 *   l13_pcp_cnt[8]      : so frame co tag theo tung PCP 0..7
 *   l13_tx_vid, l13_tx_pcp, l13_tx_dei : tag se chen khi gui (mac dinh VID 100, PCP 5, DEI 0)
 *   l13_tx_payload      : so byte payload (46..1500). 1500 -> frame 1522 byte tren day (gom CRC)
 *   l13_tx_count        : so frame gui moi lenh (1..16)
 *   l13_tx_tci          : TCI vua tao (kiem tra ham TODO MakeTci)
 *   l13_tx_ok, l13_tx_err
 *   l13_vlantr_vid, l13_vlantr_12bit : gia tri se ghi vao MACVLANTR bang lenh 3
 *   l13_macvlantr, l13_maccr        : doc lai thanh ghi (dang Hex)
 *   l13_lb_state        : 0 = ranh, 1 = vua bat LM, 2 = da gui, cho nhan
 *   l13_lb_sent, l13_lb_rx, l13_lb_result (0 = chua chay, 1 = DAT, 2 = KHONG DAT)
 *   l13_lb_wait_ms      : cho toi da bao lau sau khi gui (mac dinh 50 ms)
 *
 * l13_cmd (ghi so, tu ve 0 khi xong):
 *   1 = gui l13_tx_count frame CO TAG (broadcast, EtherType trong 0x88B5) ra day cap
 *   2 = thu loopback: bat MACCR.LM, gui l13_tx_count frame co tag, dem so frame quay ve, tat LM
 *   3 = ghi MACVLANTR = l13_vlantr_vid (+ bit VLANTC neu l13_vlantr_12bit = 1)
 *   4 = xoa moi bo dem
 *   5 = gui 1 frame KHONG tag (0x88B5) ra day cap, de so sanh
 */
#include "l13_vlan.h"
#include "main.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include <string.h>

#define L13_TPID_8021Q    0x8100U
#define L13_TPID_8021AD   0x88A8U   /* tag ngoai cua Q-in-Q (802.1ad) */
#define L13_ETYPE_TEST    0x88B5U   /* EtherType danh cho thu nghiem cuc bo (IEEE 802) */
#define L13_HDR_TAGGED    18U       /* 6 dst + 6 src + 4 tag + 2 type */
#define L13_PAYLOAD_MIN   46U       /* 18 + 46 = 64 byte truoc CRC */
#define L13_PAYLOAD_MAX   1500U     /* 18 + 1500 = 1518, +4 CRC = 1522 tren day */
#define L13_VID_SLOTS     8U

typedef struct
{
  uint16_t vid;     /* 0xFFFF = o trong */
  uint32_t count;
} L13_VidCount_t;

extern struct netif gnetif;
extern ETH_HandleTypeDef heth;

/* ---- bien quan sat ---- */
volatile uint32_t l13_rx_total = 0, l13_rx_tagged = 0, l13_rx_qinq = 0;
volatile uint32_t l13_rx_hwflag = 0, l13_rx_own = 0;
volatile uint32_t l13_last_tci = 0, l13_last_pcp = 0, l13_last_dei = 0, l13_last_vid = 0;
volatile uint32_t l13_last_inner_type = 0, l13_last_len = 0, l13_last_hwflag = 0;
volatile L13_VidCount_t l13_vid_tab[L13_VID_SLOTS];
volatile uint32_t l13_pcp_cnt[8];

volatile uint32_t l13_tx_vid = 100, l13_tx_pcp = 5, l13_tx_dei = 0;
volatile uint32_t l13_tx_payload = L13_PAYLOAD_MIN, l13_tx_count = 1;
volatile uint32_t l13_tx_tci = 0, l13_tx_ok = 0, l13_tx_err = 0;

volatile uint32_t l13_vlantr_vid = 0, l13_vlantr_12bit = 1;
volatile uint32_t l13_macvlantr = 0, l13_maccr = 0;

volatile uint32_t l13_lb_state = 0, l13_lb_sent = 0, l13_lb_rx = 0, l13_lb_result = 0;
volatile uint32_t l13_lb_wait_ms = 50;

volatile uint32_t l13_cmd = 0;

static netif_input_fn s_oldInput = NULL;
static uint8_t  s_txbuf[L13_HDR_TAGGED + L13_PAYLOAD_MAX] __ALIGNED(4);
static uint32_t s_seq = 0, s_lbTick = 0;

/* ===================== BAI 13.4: viet ham nay ===================== */

/*
 * Ghep 3 truong thanh TCI 16 bit:
 *   bit 15..13 = PCP (0..7), bit 12 = DEI (0/1), bit 11..0 = VID (0..4095)
 * Vi du: PCP 5, DEI 0, VID 100 -> 0xA064
 */
static uint16_t MakeTci(uint32_t pcp, uint32_t dei, uint32_t vid)
{
  /* TODO: dich PCP sang trai 13 bit, DEI sang trai 12 bit, OR voi VID.
           Nho cat moi truong bang mat na (0x7, 0x1, 0xFFF) truoc khi ghep. */
  (void)pcp; (void)dei; (void)vid;
  return 0;
}

/* ================================================================== */

static void CountVid(uint16_t vid)
{
  for (uint32_t i = 0; i < L13_VID_SLOTS; i++)
  {
    if (l13_vid_tab[i].vid == vid) { l13_vid_tab[i].count++; return; }
  }
  for (uint32_t i = 0; i < L13_VID_SLOTS; i++)
  {
    if (l13_vid_tab[i].vid == 0xFFFFU) { l13_vid_tab[i].vid = vid; l13_vid_tab[i].count = 1U; return; }
  }
  /* bang day: bo qua (chi 8 VID dau tien duoc dem) */
}

static void ClearCounters(void)
{
  l13_rx_total = l13_rx_tagged = l13_rx_qinq = l13_rx_hwflag = l13_rx_own = 0;
  l13_last_tci = l13_last_pcp = l13_last_dei = l13_last_vid = 0;
  l13_last_inner_type = l13_last_len = l13_last_hwflag = 0;
  for (uint32_t i = 0; i < L13_VID_SLOTS; i++) { l13_vid_tab[i].vid = 0xFFFFU; l13_vid_tab[i].count = 0; }
  for (uint32_t i = 0; i < 8U; i++) l13_pcp_cnt[i] = 0;
  l13_tx_ok = l13_tx_err = 0;
  l13_lb_sent = l13_lb_rx = l13_lb_result = 0;
}

/*
 * Hook nhan: duoc ethernetif_input() goi cho moi frame, NGAY SAU HAL_ETH_ReadData().
 * Luc nay heth.RxDescList.pRxLastRxDesc van la DESC0 cua descriptor cuoi cua frame nay.
 */
static err_t L13_Input(struct pbuf *p, struct netif *inp)
{
  l13_rx_total++;
  uint32_t hw = (heth.RxDescList.pRxLastRxDesc & ETH_DMARXDESC_VLAN) ? 1U : 0U;
  if (hw) l13_rx_hwflag++;

  if (p->len < L13_HDR_TAGGED)
  {
    return s_oldInput(p, inp);
  }

  const uint8_t *b = (const uint8_t *)p->payload;
  uint16_t tpid = (uint16_t)((b[12] << 8) | b[13]);

  if ((tpid == L13_TPID_8021Q) || (tpid == L13_TPID_8021AD))
  {
    uint16_t tci   = (uint16_t)((b[14] << 8) | b[15]);
    uint16_t inner = (uint16_t)((b[16] << 8) | b[17]);   /* Q-in-Q: day la TPID cua tag trong */

    l13_rx_tagged++;
    if (tpid == L13_TPID_8021AD) l13_rx_qinq++;
    l13_last_tci        = tci;
    l13_last_pcp        = (tci >> 13) & 0x7U;
    l13_last_dei        = (tci >> 12) & 0x1U;
    l13_last_vid        = tci & 0x0FFFU;
    l13_last_inner_type = inner;
    l13_last_len        = p->tot_len;          /* MACCR.CSTF = 1 (HAL mac dinh) -> MAC da bo 4 byte FCS */
    l13_last_hwflag     = hw;
    l13_pcp_cnt[l13_last_pcp]++;
    CountVid((uint16_t)l13_last_vid);

    /* Frame thu cua chinh bai nay? (nguon = MAC board, EtherType trong = 0x88B5, co chu "L13") */
    if ((inner == L13_ETYPE_TEST) && (memcmp(&b[6], inp->hwaddr, 6) == 0) &&
        (p->len >= L13_HDR_TAGGED + 3U) && (b[18] == 'L') && (b[19] == '1') && (b[20] == '3'))
    {
      l13_rx_own++;
      if (l13_lb_state != 0U) l13_lb_rx++;
    }

    /* lwIP dang tat ETHARP_SUPPORT_VLAN: ethernet_input() se bo frame 0x8100.
       Ta tu giai phong va bao ERR_OK (ethernetif_input chi free khi ket qua != ERR_OK). */
    pbuf_free(p);
    return ERR_OK;
  }

  return s_oldInput(p, inp);
}

/* Dung frame vao s_txbuf. tagged = 0: frame thuong 14 byte header. Tra ve do dai (khong gom CRC). */
static uint16_t BuildFrame(uint8_t tagged)
{
  uint32_t plen = l13_tx_payload;
  if (plen < L13_PAYLOAD_MIN) plen = L13_PAYLOAD_MIN;
  if (plen > L13_PAYLOAD_MAX) plen = L13_PAYLOAD_MAX;

  uint8_t *f = s_txbuf;
  memset(f, 0xFF, 6);                         /* dst = broadcast (qua duoc bo loc MAC) */
  memcpy(&f[6], gnetif.hwaddr, 6);            /* src = 00:80:E1:00:00:00 */
  uint32_t o = 12;
  if (tagged)
  {
    uint16_t tci = MakeTci(l13_tx_pcp, l13_tx_dei, l13_tx_vid);
    l13_tx_tci = tci;
    f[o++] = (uint8_t)(L13_TPID_8021Q >> 8); f[o++] = (uint8_t)(L13_TPID_8021Q & 0xFFU);
    f[o++] = (uint8_t)(tci >> 8);            f[o++] = (uint8_t)(tci & 0xFFU);
  }
  f[o++] = (uint8_t)(L13_ETYPE_TEST >> 8);   f[o++] = (uint8_t)(L13_ETYPE_TEST & 0xFFU);

  /* payload: "L13", so thu tu, roi lap day bang so tang dan */
  uint8_t *pl = &f[o];
  memset(pl, 0, plen);
  pl[0] = 'L'; pl[1] = '1'; pl[2] = '3'; pl[3] = tagged;
  pl[4] = (uint8_t)(s_seq >> 24); pl[5] = (uint8_t)(s_seq >> 16);
  pl[6] = (uint8_t)(s_seq >> 8);  pl[7] = (uint8_t)s_seq;
  for (uint32_t i = 8; i < plen; i++) pl[i] = (uint8_t)i;
  s_seq++;
  return (uint16_t)(o + plen);
}

/* Gui s_txbuf qua linkoutput. PBUF_REF: pbuf chi tro vao s_txbuf, khong ton heap lwIP.
   HAL_ETH_Transmit() la ban polling, return khi DMA gui xong -> dung lai s_txbuf ngay duoc. */
static uint8_t SendFrame(uint8_t tagged)
{
  uint16_t len = BuildFrame(tagged);
  struct pbuf *p = pbuf_alloc(PBUF_RAW, len, PBUF_REF);
  if (p == NULL) { l13_tx_err++; return 0U; }
  p->payload = s_txbuf;
  err_t e = gnetif.linkoutput(&gnetif, p);
  pbuf_free(p);
  if (e == ERR_OK) { l13_tx_ok++; return 1U; }
  l13_tx_err++;
  return 0U;
}

static uint32_t TxCount(void)
{
  uint32_t n = l13_tx_count;
  if (n < 1U) n = 1U;
  if (n > 16U) n = 16U;
  return n;
}

static void WriteVlanTag(void)
{
  uint32_t v = l13_vlantr_vid & ETH_MACVLANTR_VLANTI;
  if (l13_vlantr_12bit) v |= ETH_MACVLANTR_VLANTC;
  ETH->MACVLANTR = v;
  /* MAC can vai chu ky clock de nhan gia tri moi; doc lai cho chac */
  l13_macvlantr = ETH->MACVLANTR;
}

static void LoopbackStep(void)
{
  switch (l13_lb_state)
  {
    case 1:   /* da bat LM, doi 2 ms cho MAC on dinh roi gui */
      if (HAL_GetTick() - s_lbTick >= 2U)
      {
        uint32_t n = TxCount();
        for (uint32_t i = 0; i < n; i++) l13_lb_sent += SendFrame(1U);
        s_lbTick = HAL_GetTick();
        l13_lb_state = 2;
      }
      break;
    case 2:   /* MX_LWIP_Process() trong vong lap chinh se lay frame ve va goi L13_Input */
      if ((l13_lb_rx >= l13_lb_sent) || (HAL_GetTick() - s_lbTick >= l13_lb_wait_ms))
      {
        ETH->MACCR &= ~ETH_MACCR_LM;          /* tra MAC ve che do binh thuong */
        l13_maccr = ETH->MACCR;
        l13_lb_result = ((l13_lb_sent > 0U) && (l13_lb_rx == l13_lb_sent)) ? 1U : 2U;
        l13_lb_state = 0;
      }
      break;
    default:
      break;
  }
}

void L13_Init(void)
{
  ClearCounters();
  s_oldInput = gnetif.input;      /* thuong la ethernet_input */
  gnetif.input = L13_Input;
  l13_macvlantr = ETH->MACVLANTR;
  l13_maccr = ETH->MACCR;
}

void L13_MainFunction(void)
{
  switch (l13_cmd)
  {
    case 1:
      for (uint32_t i = 0, n = TxCount(); i < n; i++) (void)SendFrame(1U);
      break;
    case 2:
      if (l13_lb_state == 0U)
      {
        l13_lb_sent = l13_lb_rx = l13_lb_result = 0;
        ETH->MACCR |= ETH_MACCR_LM;           /* loopback trong MAC, o muc MII */
        l13_maccr = ETH->MACCR;
        s_lbTick = HAL_GetTick();
        l13_lb_state = 1;
      }
      break;
    case 3:
      WriteVlanTag();
      break;
    case 4:
      ClearCounters();
      break;
    case 5:
      (void)SendFrame(0U);
      break;
    default:
      break;
  }
  l13_cmd = 0;

  LoopbackStep();
}
