/*
 * l08_ethdrv.c - Bai 08: chay Ethernet chi bang Eth Driver AUTOSAR tu viet (Bsw/Mcal/Eth).
 * Ly thuyet: docs/lesson08-eth-driver.html, muc 9 la bai tap.
 *
 * L08_Init "gianh" khoi ETH tu HAL + lwIP:
 *   App_SetNetworkStackRunning(false) -> HAL_ETH_Stop -> Eth_Init -> Eth_SetControllerMode(ACTIVE).
 * Tu do moi frame di qua Eth_Receive / Eth_Transmit cua ta. lwIP khong chay: ping se time out,
 * nhung bai nay tu tra loi ARP cho 192.168.0.110, nen "arp -a" tren PC van thay MAC cua board.
 *
 * Bien xem trong Live Expressions:
 *   l08_init_ok        : 1 = Eth_Init thanh cong (DMA reset xong), 0 = loi (xem l08_eth.resetTimeout)
 *   l08_eth_mode       : 0 = ETH_MODE_DOWN, 1 = ETH_MODE_ACTIVE
 *   l08_rx_total, l08_rx_arp, l08_rx_ipv4, l08_rx_ipv6, l08_rx_other, l08_rx_bcast : dem frame theo EtherType
 *   l08_last_type, l08_last_len, l08_last_src[6] : frame cuoi cung (EtherType, do dai payload, MAC nguon)
 *   l08_arp_for_me     : so ARP request hoi 192.168.0.110
 *   l08_arp_replied    : so ARP reply da gui ; l08_tx_busy: so lan Eth_ProvideTxBuffer tra BUSY
 *   l08_tx_sent, l08_tx_conf_ok, l08_tx_conf_err : frame da Eth_Transmit / EthIf_TxConfirmation bao OK / loi
 *   l08_udp_rx, l08_udp_text[32] : goi UDP toi cong 50009 (PC gui bang tools/lesson08_udp.py send)
 *   l08_eth            : bo dem cua driver (Eth_Stm32_GetStats): rxFrames, rxErrors, rxMissed...
 *   l08_tx_desc0[4], l08_tx_desc1[4], l08_tx_desc2[4] : anh chup vong descriptor Tx (Hex)
 *   l08_rx_cpu_owned   : so descriptor Rx dang OWN = 0 (CPU giu, cho Eth_Receive)
 *   l08_mac_100m, l08_mac_fd : MAC dang chay 100 Mbit/s? full duplex? (theo PHY, cap nhat moi 1 s)
 *   l08_mii_reg, l08_mii_val : doc thanh ghi PHY bang Eth_ReadMii (lenh 6)
 *   l08_hdr_ok, l08_hdr_bad  : bai 8.4 - ket qua so sanh L08_DecodeHeader voi driver
 *   l08_txd_ok, l08_txd_bad  : bai 8.5 - ket qua so sanh L08_TxDes0/L08_TxDes1 voi driver
 *
 * l08_cmd (ghi so, tu ve 0 khi xong):
 *   1 = gui 1 goi UDP broadcast toi 255.255.255.255:50008 (PC: python tools/lesson08_udp.py listen)
 *   2 = gui 1 frame broadcast EtherType 0x88B5 (EtherType thu nghiem cuc bo, IEEE 802)
 *   3 = gui gratuitous ARP ("192.168.0.110 la 00:80:E1:00:00:00")
 *   4 = Eth_SetControllerMode(DOWN)     5 = Eth_SetControllerMode(ACTIVE)
 *   6 = Eth_ReadMii(thanh ghi l08_mii_reg) -> l08_mii_val
 *   9 = xoa cac bo dem cua bai
 */
#include "l08_ethdrv.h"
#include "app_main.h"
#include "eth_diag.h"
#include "main.h"
#include "Eth.h"
#include "EthIf.h"
#include <string.h>

#define L08_CTRL          EthConf_EthCtrlConfig_EthCtrl0
#define L08_ETYPE_IPV4    0x0800U
#define L08_ETYPE_ARP     0x0806U
#define L08_ETYPE_IPV6    0x86DDU
#define L08_ETYPE_TEST    0x88B5U   /* IEEE 802 Local Experimental EtherType 1 */
#define L08_UDP_PORT_TX   50008U
#define L08_UDP_PORT_RX   50009U

extern ETH_HandleTypeDef heth;

/* ---------------- Bien quan sat ---------------- */
volatile uint32_t l08_init_ok = 0, l08_eth_mode = 0;
volatile uint32_t l08_rx_total = 0, l08_rx_arp = 0, l08_rx_ipv4 = 0, l08_rx_ipv6 = 0, l08_rx_other = 0, l08_rx_bcast = 0;
volatile uint32_t l08_last_type = 0, l08_last_len = 0;
volatile uint8_t  l08_last_src[6];
volatile uint32_t l08_arp_for_me = 0, l08_arp_replied = 0, l08_tx_busy = 0;
volatile uint32_t l08_tx_sent = 0, l08_tx_conf_ok = 0, l08_tx_conf_err = 0;
volatile uint32_t l08_udp_rx = 0;
volatile char     l08_udp_text[32];
volatile Eth_Stm32_StatsType l08_eth;
volatile uint32_t l08_tx_desc0[ETH_TX_BUF_TOTAL], l08_tx_desc1[ETH_TX_BUF_TOTAL], l08_tx_desc2[ETH_TX_BUF_TOTAL];
volatile uint32_t l08_rx_cpu_owned = 0;
volatile uint32_t l08_mac_100m = 1, l08_mac_fd = 1;
volatile uint32_t l08_mii_reg = 1, l08_mii_val = 0;
volatile uint32_t l08_hdr_ok = 0, l08_hdr_bad = 0;
volatile uint32_t l08_txd_ok = 0, l08_txd_bad = 0;
volatile uint8_t  l08_my_ip[4] = { 192, 168, 0, 110 };
volatile uint32_t l08_cmd = 0;

static uint8_t  s_phyAddr = 1U;
static uint32_t s_tickSnap = 0, s_tickPhy = 0;
static uint16_t s_ipId = 1;
static uint32_t s_seq = 0;

static const uint8_t BCAST[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

/* ===================== BAI 8.4: giai ma header (viec Eth_Receive lam) ===================== */

typedef struct
{
  uint16_t       type;        /* EtherType, byte 12-13, big endian */
  uint8_t        isBc;        /* 1 neu MAC dich = FF:FF:FF:FF:FF:FF */
  const uint8_t *src;         /* con tro toi MAC nguon (byte 6) */
  uint16_t       payloadLen;  /* do dai sau header 14 byte */
} L08_Hdr_t;

/* frame: con tro toi byte dau tien cua frame (MAC dich). frameLen: do dai frame KHONG gom CRC */
static void L08_DecodeHeader(const uint8_t *frame, uint16_t frameLen, L08_Hdr_t *h)
{
  /* TODO: dien 4 truong cua *h tu frame[] va frameLen */
  (void)frame;
  (void)frameLen;
  h->type = 0;
  h->isBc = 0;
  h->src = NULL;
  h->payloadLen = 0;
}

/* ===================== BAI 8.5: descriptor Tx (viec Eth_Transmit lam) ===================== */

/* Gia tri DESC0 cho frame nam tron trong 1 buffer, chain mode, chen checksum phan cung.
 * Dung cac macro ETH_STM32_TDES0_* trong Eth.h. */
static uint32_t L08_TxDes0(void)
{
  /* TODO: OWN | FS | LS | CIC = 11 | TCH */
  return 0;
}

/* Gia tri DESC1: do dai buffer 1 (TBS1, bit [12:0]) = do dai ca frame tinh tu MAC dich */
static uint32_t L08_TxDes1(uint16_t frameLen)
{
  /* TODO */
  (void)frameLen;
  return 0;
}

/* ========================================================================================= */

static uint16_t Rd16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static void Wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

/* Doi chieu bai 8.5: tim descriptor vua dien (DESC2 = dau buffer) va so voi gia tri cua ban */
static void CheckTxDesc(const uint8_t *payload, uint16_t len)
{
  const Eth_Stm32_DescType *ring = Eth_Stm32_GetTxDescRing(L08_CTRL);
  uint32_t frameAddr = (uint32_t)(payload - ETH_HEADER_LEN);

  for (uint32_t i = 0; i < ETH_TX_BUF_TOTAL; i++)
  {
    if (ring[i].Des2 == frameAddr)
    {
      uint32_t d0 = ring[i].Des0, d1 = ring[i].Des1;
      uint32_t s0 = L08_TxDes0(), s1 = L08_TxDes1((uint16_t)(len + ETH_HEADER_LEN));
      /* DMA co the da gui xong va xoa OWN + ghi trang thai: chi so cac bit dieu khien */
      if (((d0 & ETH_STM32_TDES0_CTRL_MSK) == (s0 & ETH_STM32_TDES0_CTRL_MSK)) &&
          ((s0 & ETH_STM32_TDES0_OWN) != 0U) && (d1 == s1))
      {
        l08_txd_ok++;
      }
      else
      {
        l08_txd_bad++;
      }
      return;
    }
  }
}

/* Chuoi goi AUTOSAR: Eth_ProvideTxBuffer -> dien payload -> Eth_Transmit. TxConfirmation den sau. */
static Std_ReturnType L08_Send(Eth_FrameType type, const uint8_t *dst, const uint8_t *payload, uint16_t len)
{
  Eth_BufIdxType idx;
  uint8_t *buf;
  uint16_t want = len;

  BufReq_ReturnType r = Eth_ProvideTxBuffer(L08_CTRL, 0U, &idx, &buf, &want);
  if (r != BUFREQ_OK)
  {
    if (r == BUFREQ_E_BUSY) l08_tx_busy++;
    return E_NOT_OK;
  }
  memcpy(buf, payload, len);
  if (Eth_Transmit(L08_CTRL, idx, type, TRUE, len, dst) != E_OK)
  {
    return E_NOT_OK;
  }
  l08_tx_sent++;
  CheckTxDesc(buf, len);
  return E_OK;
}

/* ARP (RFC 826): 28 byte. oper 1 = request, 2 = reply */
static Std_ReturnType L08_SendArp(uint16_t oper, const uint8_t *dstMac, const uint8_t *tha, const uint8_t *tpa)
{
  uint8_t a[28];
  uint8_t myMac[6];
  Eth_GetPhysAddr(L08_CTRL, myMac);

  Wr16(&a[0], 1U);             /* HTYPE = Ethernet */
  Wr16(&a[2], L08_ETYPE_IPV4); /* PTYPE = IPv4 */
  a[4] = 6U; a[5] = 4U;        /* HLEN, PLEN */
  Wr16(&a[6], oper);
  memcpy(&a[8], myMac, 6);                       /* SHA: MAC cua board */
  for (int i = 0; i < 4; i++) a[14 + i] = l08_my_ip[i];  /* SPA: 192.168.0.110 */
  memcpy(&a[18], tha, 6);                        /* THA */
  memcpy(&a[24], tpa, 4);                        /* TPA */
  return L08_Send(L08_ETYPE_ARP, dstMac, a, sizeof(a));
}

static void HandleArp(const uint8_t *p, uint16_t len)
{
  if (len < 28U) return;
  if (Rd16(&p[0]) != 1U || Rd16(&p[2]) != L08_ETYPE_IPV4 || p[4] != 6U || p[5] != 4U) return;
  if (Rd16(&p[6]) != 1U) return;                                  /* chi tra loi request */
  for (int i = 0; i < 4; i++) { if (p[24 + i] != l08_my_ip[i]) return; }  /* TPA co phai minh? */

  l08_arp_for_me++;
  /* Tra loi ngay trong callback: p[] chi con hop le trong luc EthIf_RxIndication dang chay */
  if (L08_SendArp(2U, &p[8], &p[8], &p[14]) == E_OK)
  {
    l08_arp_replied++;
  }
}

static void HandleIpv4(const uint8_t *p, uint16_t len)
{
  if (len < 28U || (p[0] >> 4) != 4U) return;
  uint16_t ihl = (uint16_t)((p[0] & 0x0FU) * 4U);
  if (p[9] != 17U || len < ihl + 8U) return;                     /* chi UDP */
  const uint8_t *u = &p[ihl];
  if (Rd16(&u[2]) != L08_UDP_PORT_RX) return;

  l08_udp_rx++;
  uint16_t n = (uint16_t)(Rd16(&u[4]) - 8U);
  if (n > len - ihl - 8U) n = (uint16_t)(len - ihl - 8U);
  if (n > sizeof(l08_udp_text) - 1U) n = sizeof(l08_udp_text) - 1U;
  for (uint16_t i = 0; i < n; i++) l08_udp_text[i] = (char)u[8 + i];
  l08_udp_text[n] = 0;
}

/* Hook nhan frame, dang ky voi EthIf ban toi gian. Goi tu Eth_Receive -> EthIf_RxIndication */
static void L08_RxHook(uint8 CtrlIdx, Eth_FrameType FrameType, boolean IsBroadcast,
                       const uint8 *PhysAddrPtr, const Eth_DataType *DataPtr, uint16 LenByte)
{
  (void)CtrlIdx;
  l08_rx_total++;
  if (IsBroadcast) l08_rx_bcast++;
  l08_last_type = FrameType;
  l08_last_len = LenByte;
  for (int i = 0; i < 6; i++) l08_last_src[i] = PhysAddrPtr[i];

  /* Bai 8.4: driver cua ta dat payload ngay sau header 14 byte trong cung buffer,
   * nen DataPtr - 14 la dau frame. (Chi dung cho bai tap: AUTOSAR khong hua dieu nay.) */
  {
    L08_Hdr_t h;
    L08_DecodeHeader(DataPtr - ETH_HEADER_LEN, (uint16_t)(LenByte + ETH_HEADER_LEN), &h);
    if (h.type == FrameType && h.isBc == (IsBroadcast ? 1U : 0U) && h.src == PhysAddrPtr && h.payloadLen == LenByte)
      l08_hdr_ok++;
    else
      l08_hdr_bad++;
  }

  switch (FrameType)
  {
    case L08_ETYPE_ARP:  l08_rx_arp++;  HandleArp(DataPtr, LenByte); break;
    case L08_ETYPE_IPV4: l08_rx_ipv4++; HandleIpv4(DataPtr, LenByte); break;
    case L08_ETYPE_IPV6: l08_rx_ipv6++; break;
    default:             l08_rx_other++; break;
  }
}

static void L08_TxConfHook(uint8 CtrlIdx, Eth_BufIdxType BufIdx, Std_ReturnType Result)
{
  (void)CtrlIdx;
  (void)BufIdx;
  if (Result == E_OK) l08_tx_conf_ok++; else l08_tx_conf_err++;
}

/* Goi UDP broadcast tu dung: IPv4 20 byte + UDP 8 byte + chuoi. Checksum IP va UDP de 0:
 * phan cung chen vao (CIC = 11), giong cach lwIP lam voi CHECKSUM_GEN_* = 0. */
static void L08_SendUdpBroadcast(void)
{
  uint8_t p[20 + 8 + 32];
  int n = 0;
  char msg[32];
  uint32_t s = ++s_seq;

  /* chuoi "AUTOSAR Eth L08 #<so>" */
  const char *pre = "AUTOSAR Eth L08 #";
  while (pre[n]) { msg[n] = pre[n]; n++; }
  char tmp[10]; int k = 0;
  do { tmp[k++] = (char)('0' + s % 10U); s /= 10U; } while (s && k < 10);
  while (k) msg[n++] = tmp[--k];

  memset(p, 0, sizeof(p));
  p[0] = 0x45;                                     /* IPv4, IHL = 5 */
  Wr16(&p[2], (uint16_t)(20 + 8 + n));             /* total length */
  Wr16(&p[4], s_ipId++);
  p[8] = 64;                                       /* TTL */
  p[9] = 17;                                       /* UDP */
  for (int i = 0; i < 4; i++) { p[12 + i] = l08_my_ip[i]; p[16 + i] = 255; }
  Wr16(&p[20], L08_UDP_PORT_TX);
  Wr16(&p[22], L08_UDP_PORT_TX);
  Wr16(&p[24], (uint16_t)(8 + n));
  memcpy(&p[28], msg, (size_t)n);
  (void)L08_Send(L08_ETYPE_IPV4, BCAST, p, (uint16_t)(28 + n));
}

/* "EthTrcv tam": doc PHYSCSR bang Eth_ReadMii va cho MAC chay cung toc do voi PHY.
 * Bai 9 thay doan nay bang EthTrcv_GetBaudRate / EthTrcv_GetDuplexMode. */
static void L08_FollowPhy(void)
{
  uint16_t scsr = 0;
  if (Eth_ReadMii(L08_CTRL, s_phyAddr, 31U, &scsr) != E_OK) return;
  if ((scsr & 0x1000U) == 0U) return;              /* auto-negotiation chua xong */
  uint32_t is100 = (scsr & 0x0008U) ? 1U : 0U;     /* bit 3: 100 Mbit/s */
  uint32_t isFd  = (scsr & 0x0010U) ? 1U : 0U;     /* bit 4: full duplex */
  if (is100 != l08_mac_100m || isFd != l08_mac_fd)
  {
    (void)Eth_Stm32_SetSpeedDuplex(L08_CTRL,
                                   is100 ? ETHTRCV_BAUD_RATE_100MBIT : ETHTRCV_BAUD_RATE_10MBIT,
                                   isFd ? ETHTRCV_DUPLEX_MODE_FULL : ETHTRCV_DUPLEX_MODE_HALF);
    l08_mac_100m = is100;
    l08_mac_fd = isFd;
  }
}

static void Snapshot(void)
{
  const Eth_Stm32_DescType *tx = Eth_Stm32_GetTxDescRing(L08_CTRL);
  const Eth_Stm32_DescType *rx = Eth_Stm32_GetRxDescRing(L08_CTRL);
  Eth_Stm32_StatsType st;
  Eth_ModeType m = ETH_MODE_DOWN;
  uint32_t cpu = 0;

  for (uint32_t i = 0; i < ETH_TX_BUF_TOTAL; i++)
  {
    l08_tx_desc0[i] = tx[i].Des0;
    l08_tx_desc1[i] = tx[i].Des1;
    l08_tx_desc2[i] = tx[i].Des2;
  }
  for (uint32_t i = 0; i < ETH_RX_BUF_TOTAL; i++)
  {
    if ((rx[i].Des0 & ETH_STM32_RDES0_OWN) == 0U) cpu++;
  }
  l08_rx_cpu_owned = cpu;
  Eth_Stm32_GetStats(L08_CTRL, &st);
  l08_eth = st;
  if (Eth_GetControllerMode(L08_CTRL, &m) == E_OK) l08_eth_mode = (uint32_t)m;
}

static void ResetCounters(void)
{
  l08_rx_total = l08_rx_arp = l08_rx_ipv4 = l08_rx_ipv6 = l08_rx_other = l08_rx_bcast = 0;
  l08_arp_for_me = l08_arp_replied = l08_tx_busy = 0;
  l08_tx_sent = l08_tx_conf_ok = l08_tx_conf_err = 0;
  l08_udp_rx = 0;
  l08_hdr_ok = l08_hdr_bad = l08_txd_ok = l08_txd_bad = 0;
}

void L08_Init(void)
{
  Eth_ModeType m = ETH_MODE_DOWN;

  /* 1. lwIP + EthDiag ngung goi HAL_ETH_ReadData / ReadPHYRegister */
  App_SetNetworkStackRunning(false);
  /* 2. Dung DMA/MAC do HAL khoi dong (tra HAL_ERROR neu HAL chua Start vi luc do chua co link: khong sao) */
  (void)HAL_ETH_Stop(&heth);
  if (EthDiag_PhyAddr() != 0xFFU) s_phyAddr = EthDiag_PhyAddr();

  /* 3. Driver cua ta: reset MAC/DMA, descriptor rieng, roi bat */
  Eth_Init(&Eth_Config);
  EthIf_SetTestHooks(L08_RxHook, L08_TxConfHook);
  if (Eth_SetControllerMode(L08_CTRL, ETH_MODE_ACTIVE) == E_OK &&
      Eth_GetControllerMode(L08_CTRL, &m) == E_OK && m == ETH_MODE_ACTIVE)
  {
    l08_init_ok = 1U;
  }
  l08_mac_100m = 1U;  /* Eth_Cfg: mac dinh 100M full duplex */
  l08_mac_fd = 1U;
  L08_FollowPhy();
  s_tickSnap = s_tickPhy = HAL_GetTick();
  Snapshot();
}

void L08_MainFunction(void)
{
  switch (l08_cmd)
  {
    case 1: L08_SendUdpBroadcast(); break;
    case 2:
    {
      static const char txt[] = "AUTOSAR Eth_Transmit test frame (bai 8)";
      (void)L08_Send(L08_ETYPE_TEST, BCAST, (const uint8_t *)txt, (uint16_t)sizeof(txt));
      break;
    }
    case 3:
    {
      /* Gratuitous ARP: request hoi chinh IP cua minh, gui broadcast */
      static const uint8_t zero[6] = { 0 };
      uint8_t ip[4] = { l08_my_ip[0], l08_my_ip[1], l08_my_ip[2], l08_my_ip[3] };
      (void)L08_SendArp(1U, BCAST, zero, ip);
      break;
    }
    case 4: (void)Eth_SetControllerMode(L08_CTRL, ETH_MODE_DOWN); break;
    case 5: (void)Eth_SetControllerMode(L08_CTRL, ETH_MODE_ACTIVE); break;
    case 6:
    {
      uint16_t v = 0;
      l08_mii_val = (Eth_ReadMii(L08_CTRL, s_phyAddr, (uint8)(l08_mii_reg & 0x1FU), &v) == E_OK) ? v : 0xFFFFFFFFUL;
      break;
    }
    case 9: ResetCounters(); break;
    default: break;
  }
  l08_cmd = 0;

  /* Vai tro EthIf_MainFunctionRx/Tx: lay frame, xac nhan frame da gui */
  EthIf_MainFunctionRx();
  EthIf_MainFunctionTx();
  Eth_MainFunction();

  if (HAL_GetTick() - s_tickPhy >= 1000U)
  {
    s_tickPhy = HAL_GetTick();
    L08_FollowPhy();
  }
  if (HAL_GetTick() - s_tickSnap >= 100U)
  {
    s_tickSnap = HAL_GetTick();
    Snapshot();
  }
}
