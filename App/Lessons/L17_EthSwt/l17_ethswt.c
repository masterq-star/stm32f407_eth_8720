/*
 * l17_ethswt.c - Bai 17: EthSwt - driver switch Ethernet. Mach KHONG co switch IC: EthSwt
 * (Bsw/Ecual/EthSwt) la switch MEM 4 cong chay trong MCU. Bai nay gan 2 "ECU ao" vao 2 cong noi bo.
 * Ly thuyet: docs/lesson17-ethswt.html, muc 9 la bai tap. Cong cu PC: tools/lesson17_ethswt.py
 *
 * Topo (EthSwt_Cfg.c):
 *   P0 Host   : lwIP cua board, 192.168.0.110, MAC 00:80:E1:00:00:00 (dong ARL tinh)
 *   P1 Uplink : Eth controller + LAN8720A -> day cap -> PC
 *   P2 VEcuA  : ECU ao A, MAC 02:00:00:00:00:02, IP L17_VECU_A_IP (mac dinh 192.168.0.112)
 *   P3 VEcuB  : ECU ao B, MAC 02:00:00:00:00:03, IP L17_VECU_B_IP (mac dinh 192.168.0.113)
 *   ECU ao tra loi ARP, ICMP echo (ping) va UDP echo cong 7. Frame giua P0, P2, P3 khong ra day.
 *   CANH BAO: .112/.113 phai CHUA co may nao dung trong LAN cua ban (ping thu truoc khi nap).
 *
 * L17_Init: App_SetNetworkStackRunning(false) -> HAL_ETH_Stop -> BswStack_Init(ETHSM)
 *   -> EthSwt_Init (mo bo loc MAC Eth, them dong ARL tinh cho MAC host)
 *   -> EthIf_Lsn_SetSwitchHooks (thay cau hinh EthIfSwitch) -> gan 2 ECU ao vao P2, P3
 *   -> EthSwt_SetSwitchPortMode(ACTIVE) cho 4 cong (giong EthIf_StartAllPorts) -> ComM FULL.
 *
 * Bien xem trong Live Expressions:
 *   l17_ethsm_state, l17_ip[4]      : nhu bai 11 (3 = ONLINE)
 *   l17_port[4]                     : moi cong: mode (1 ACTIVE), link, rx, tx, rx_drop, tx_drop, mirror, learn
 *   l17_arl[32], l17_arl_used       : bang ARL: mac, vid, port, is_static, age_s
 *   l17_known_uc, l17_unknown_uc, l17_flood_bcmc, l17_filtered, l17_host_filtered
 *   l17_learned, l17_moved, l17_aged, l17_arl_full, l17_aging_s, l17_learning (1 = dang hoc)
 *   l17_mirrored, l17_mirror_on, l17_steered, l17_queued, l17_queue_full
 *   l17_last_mgmt_port, l17_last_tail_tag, l17_host_rx_from[4] : management info (tail tag) cua
 *                                     frame host nhan: cong vao nao
 *   l17_vecu[2]                     : ECU ao A/B: rx, ignored, arp_req, arp_rep, icmp_req, icmp_rep, udp_echo, garp
 *   l17_host_echo_tx, l17_host_echo_rx, l17_host_echo_err, l17_host_echo_from (byte cuoi IP),
 *   l17_host_echo_rtt_ms            : lenh 8/9 - lwIP (host) gui UDP echo toi ECU ao
 *   l17_lookup_port                 : lenh 18 - EthSwt_GetPortMacAddr(l17_static_mac)
 *   l17_fwd_ok, l17_fwd_bad         : bai 17.6 - L17_ForwardMask so voi EthSwt_Lsn_ForwardMask (lenh 12)
 *   l17_live_ok, l17_live_bad, l17_bad_in, l17_bad_ref, l17_bad_mine : so sanh tren moi frame that
 *
 * l17_cmd (ghi so, tu ve 0 khi xong). Tham so: l17_arg (mac dinh 2), l17_arg2 (mac dinh 1):
 *   1 = cong l17_arg DOWN           2 = cong l17_arg ACTIVE        (EthSwt_SetSwitchPortMode)
 *   3 = bat/tat hoc MAC tren moi cong (EthSwt_SetMacLearningMode)
 *   4 = xoa ARL dong                5 = them dong tinh l17_static_mac -> cong l17_arg
 *   6 = mirror: vao + ra cong l17_arg -> capture cong l17_arg2, bat
 *   7 = tat mirror
 *   8 = host gui UDP echo toi ECU ao A   9 = ... toi ECU ao B
 *  10 = host gui 1 frame 0x88B5 broadcast CHI toi cong l17_arg (EthSwt_SetMgmtInfo, tail tag)
 *  11 = ECU ao o cong l17_arg (2 hoac 3) gui gratuitous ARP
 *  12 = tu kiem tra bai 17.6
 *  13 = bo cong l17_arg khoi VLAN 1    14 = them lai (EthSwt_EnableVlan)
 *  15 = tuoi ARL = l17_arg giay (0 = khong lao hoa)
 *  16 = EthSwt_StoreConfiguration     17 = EthSwt_ResetConfiguration
 *  18 = tra cong cua MAC l17_static_mac (EthSwt_GetPortMacAddr) -> l17_lookup_port
 *  19 = xoa bo dem
 */
#include "l17_ethswt.h"
#include "app_main.h"
#include "main.h"
#include "BswStack.h"
#include "EthIf.h"
#include "EthSwt.h"
#include "TcpIp.h"
#include "EthSM.h"
#include "ComM.h"
#include "lwip/udp.h"
#include "lwip/pbuf.h"
#include "lwip/ip_addr.h"
#include <string.h>

/* IP cua 2 ECU ao: doi o day neu LAN cua ban da dung .112/.113 */
#define L17_VECU_A_IP   { 192U, 168U, 0U, 112U }
#define L17_VECU_B_IP   { 192U, 168U, 0U, 113U }
#define L17_UDP_ECHO_PORT   7U
#define L17_HOST_UDP_PORT   50017U
#define L17_ETYPE_TEST      0x88B5U

#define P_HOST   EthSwtConf_EthSwtPort_Host
#define P_UP     EthSwtConf_EthSwtPort_Uplink
#define P_A      EthSwtConf_EthSwtPort_VEcuA
#define P_B      EthSwtConf_EthSwtPort_VEcuB
#define SW0      EthSwtConf_EthSwtConfig_Switch0

extern ETH_HandleTypeDef heth;

typedef struct { uint32_t mode, link, rx, tx, rx_drop, tx_drop, mirror, learn; } L17_PortRow;
typedef struct { uint8_t mac[6]; uint16_t vid; uint8_t port; uint8_t is_static; uint32_t age_s; } L17_ArlRow;
typedef struct { uint32_t rx, ignored, arp_req, arp_rep, icmp_req, icmp_rep, udp_echo, garp; } L17_VEcuRow;

volatile uint32_t l17_ethsm_state = 0;
volatile uint8_t  l17_ip[4];
volatile L17_PortRow l17_port[ETHSWT_NUM_PORTS];
volatile L17_ArlRow  l17_arl[ETHSWT_ARL_SIZE];
volatile uint32_t l17_arl_used = 0;
volatile uint32_t l17_known_uc = 0, l17_unknown_uc = 0, l17_flood_bcmc = 0, l17_filtered = 0, l17_host_filtered = 0;
volatile uint32_t l17_learned = 0, l17_moved = 0, l17_aged = 0, l17_arl_full = 0, l17_aging_s = 0, l17_learning = 1;
volatile uint32_t l17_mirrored = 0, l17_mirror_on = 0, l17_steered = 0, l17_queued = 0, l17_queue_full = 0;
volatile uint32_t l17_last_mgmt_port = 0, l17_last_tail_tag = 0;
volatile uint32_t l17_host_rx_from[ETHSWT_NUM_PORTS];
volatile L17_VEcuRow l17_vecu[2];
volatile uint32_t l17_host_echo_tx = 0, l17_host_echo_rx = 0, l17_host_echo_err = 0;
volatile uint32_t l17_host_echo_from = 0, l17_host_echo_rtt_ms = 0;
volatile uint8_t  l17_static_mac[6] = { 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x99U };
volatile uint32_t l17_lookup_port = 0xFFU;
volatile uint32_t l17_fwd_ok = 0, l17_fwd_bad = 0;
volatile uint32_t l17_live_ok = 0, l17_live_bad = 0, l17_bad_in = 0, l17_bad_ref = 0, l17_bad_mine = 0;
volatile uint32_t l17_arg = 2, l17_arg2 = 1;
volatile uint32_t l17_cmd = 0;

typedef struct { uint8_t port; uint8_t mac[6]; uint8_t ip[4]; } L17_VEcuCfg;
static const L17_VEcuCfg s_vecuCfg[2] =
{
  { P_A, { 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x02U }, L17_VECU_A_IP },
  { P_B, { 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x03U }, L17_VECU_B_IP },
};

static const uint8_t s_bcast[6] = { 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU };
static uint8_t  s_tx[ETHSWT_FRAME_MAX_LEN];   /* frame tra loi cua ECU ao */
static struct udp_pcb *s_pcb = NULL;
static uint32_t s_echoT0 = 0U, s_echoSeq = 0U;
static uint32_t s_tickObs = 0U, s_tickLink = 0U;

/* ===================== BAI 17.6: quyet dinh chuyen frame ===================== */

/* Tra ve mat na cong ra (bit n = cong n) cho 1 frame vao cong inPort, MAC dich dst, VLAN vid.
 * Quy tac cua switch hoc (802.1D, rut gon):
 *   - Cong vao khong chuyen duoc (DOWN hoac khong thuoc VLAN vid) -> 0 (bo frame)
 *   - dst la unicast VA co trong ARL (EthSwt_Lsn_ArlLookup):
 *       + cong tim thay == inPort -> 0 (loc: khong gui nguoc ra cong vao)
 *       + nguoc lai -> chi bit cua cong do, neu cong do chuyen duoc (EthSwt_Lsn_PortCanForward)
 *   - Con lai (broadcast, multicast: bit 0 cua dst[0] = 1; hoac unicast chua biet) -> flood:
 *       moi cong p != inPort ma EthSwt_Lsn_PortCanForward(p, vid) */
static uint8_t L17_ForwardMask(uint8_t inPort, const uint8_t *dst, uint16_t vid)
{
  /* TODO */
  (void)inPort; (void)dst; (void)vid;
  return 0U;
}

/* ============================================================================================== */

static void L17_FrameHook(uint8 InPort, const uint8 *DstMac, const uint8 *SrcMac, uint16 Vid, uint8 EgressMask)
{
  uint8_t mine = L17_ForwardMask(InPort, DstMac, Vid);
  (void)SrcMac;
  if (mine == EgressMask) { l17_live_ok++; }
  else
  {
    l17_live_bad++;
    l17_bad_in = InPort;
    l17_bad_ref = EgressMask;
    l17_bad_mine = mine;
  }
}

static void L17_ForwardSelfTest(void)
{
  static const uint8_t mcast[6] = { 0x01U, 0x00U, 0x5EU, 0x00U, 0x00U, 0xFBU };
  static const uint8_t unk[6]   = { 0x02U, 0xAAU, 0xBBU, 0xCCU, 0xDDU, 0xEEU };
  uint8_t host[6];
  const uint8_t *dst[8];
  uint8_t in[8];
  uint32_t k;

  EthIf_GetPhysAddr(EthIfConf_EthIfController_EthIfCtrl0, host);
  dst[0] = s_bcast;            in[0] = P_UP;    /* broadcast tu PC */
  dst[1] = host;               in[1] = P_UP;    /* PC -> board */
  dst[2] = host;               in[2] = P_HOST;  /* dich o ngay cong vao */
  dst[3] = s_vecuCfg[0].mac;   in[3] = P_UP;    /* PC -> ECU ao A (da hoc hoac chua) */
  dst[4] = unk;                in[4] = P_HOST;  /* unicast chua biet */
  dst[5] = mcast;              in[5] = P_A;     /* multicast tu ECU ao */
  dst[6] = s_vecuCfg[1].mac;   in[6] = P_A;     /* ECU ao A -> B */
  dst[7] = host;               in[7] = P_B;     /* ECU ao B -> host */
  l17_fwd_ok = l17_fwd_bad = 0;
  for (k = 0; k < 8U; k++)
  {
    if (L17_ForwardMask(in[k], dst[k], ETHSWT_DEFAULT_VID) == EthSwt_Lsn_ForwardMask(in[k], dst[k], ETHSWT_DEFAULT_VID))
      l17_fwd_ok++;
    else
      l17_fwd_bad++;
  }
}

/* ---------------- 2 ECU ao: ARP, ICMP echo, UDP echo ---------------- */

static uint16_t L17_Csum(const uint8_t *p, uint32_t n, uint32_t sum)
{
  while (n > 1U) { sum += ((uint32_t)p[0] << 8) | p[1]; p += 2; n -= 2U; }
  if (n != 0U) { sum += (uint32_t)p[0] << 8; }
  while ((sum >> 16) != 0U) { sum = (sum & 0xFFFFU) + (sum >> 16); }
  return (uint16_t)~sum;
}

static void L17_Put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)(v & 0xFFU); }

/* Gui frame cua ECU ao vao switch (dem toi thieu 60 byte nhu tren day) */
static void L17_VEcuSend(uint8_t port, uint8_t *f, uint16_t len)
{
  if (len < 60U) { memset(&f[len], 0, 60U - len); len = 60U; }
  (void)EthSwt_Lsn_PortTransmit(port, f, len);
}

static void L17_ArpBuild(uint8_t *f, const L17_VEcuCfg *c, uint16_t oper, const uint8_t *dstMac,
                         const uint8_t *tha, const uint8_t *tpa)
{
  memcpy(&f[0], dstMac, 6U);
  memcpy(&f[6], c->mac, 6U);
  L17_Put16(&f[12], 0x0806U);
  L17_Put16(&f[14], 1U);          /* HTYPE Ethernet */
  L17_Put16(&f[16], 0x0800U);     /* PTYPE IPv4 */
  f[18] = 6U; f[19] = 4U;
  L17_Put16(&f[20], oper);
  memcpy(&f[22], c->mac, 6U);     /* SHA */
  memcpy(&f[28], c->ip, 4U);      /* SPA */
  memcpy(&f[32], tha, 6U);        /* THA */
  memcpy(&f[38], tpa, 4U);        /* TPA */
}

static void L17_VEcuGarp(uint32_t k)
{
  static const uint8_t zero[6] = { 0U, 0U, 0U, 0U, 0U, 0U };
  const L17_VEcuCfg *c = &s_vecuCfg[k];
  L17_ArpBuild(s_tx, c, 1U, s_bcast, zero, c->ip);   /* gratuitous ARP: hoi chinh IP cua minh */
  l17_vecu[k].garp++;
  L17_VEcuSend(c->port, s_tx, 42U);
}

static void L17_VEcuRx(uint8 PortIdx, const uint8 *FramePtr, uint16 FrameLen)
{
  uint32_t k = (PortIdx == P_A) ? 0U : 1U;
  const L17_VEcuCfg *c = &s_vecuCfg[k];
  volatile L17_VEcuRow *v = &l17_vecu[k];
  uint16_t type;

  v->rx++;
  /* Bo loc MAC cua ECU ao: chi nhan broadcast va MAC cua minh */
  if ((memcmp(FramePtr, s_bcast, 6U) != 0) && (memcmp(FramePtr, c->mac, 6U) != 0)) { v->ignored++; return; }
  if (FrameLen < 42U) { v->ignored++; return; }
  type = (uint16_t)(((uint16_t)FramePtr[12] << 8) | FramePtr[13]);

  if (type == 0x0806U)
  {
    uint16_t oper = (uint16_t)(((uint16_t)FramePtr[20] << 8) | FramePtr[21]);
    if ((oper == 1U) && (memcmp(&FramePtr[38], c->ip, 4U) == 0) && (memcmp(&FramePtr[28], c->ip, 4U) != 0))
    {
      v->arp_req++;
      L17_ArpBuild(s_tx, c, 2U, &FramePtr[22], &FramePtr[22], &FramePtr[28]);   /* tra loi cho nguoi hoi */
      v->arp_rep++;
      L17_VEcuSend(c->port, s_tx, 42U);
    }
    else { v->ignored++; }
    return;
  }
  if (type == 0x0800U)
  {
    const uint8_t *ip = &FramePtr[14];
    uint32_t ihl = (uint32_t)(ip[0] & 0x0FU) * 4U;
    uint32_t tot = ((uint32_t)ip[2] << 8) | ip[3];
    uint8_t *o = s_tx;
    uint8_t *oip = &o[14];

    if (((ip[0] >> 4) != 4U) || (ihl < 20U) || (tot < ihl + 8U) || ((14U + tot) > FrameLen) ||
        (memcmp(&ip[16], c->ip, 4U) != 0) || (((((uint32_t)ip[6] << 8) | ip[7]) & 0x3FFFU) != 0U))
    {
      v->ignored++;                                   /* khong phai IPv4 cho minh, hoac la manh (fragment) */
      return;
    }
    /* Dung frame tra loi tu ban sao: doi MAC, doi IP, TTL moi, checksum tinh lai bang phan mem.
     * (Ra cong P1, MAC STM32 con chen checksum lan nua - CIC = 11 - ket qua nhu nhau.) */
    memcpy(o, FramePtr, 14U + tot);
    memcpy(&o[0], &FramePtr[6], 6U);
    memcpy(&o[6], c->mac, 6U);
    memcpy(&oip[12], c->ip, 4U);
    memcpy(&oip[16], &ip[12], 4U);
    oip[8] = 64U;                                     /* TTL */
    if (ip[9] == 1U && ip[ihl] == 8U)                 /* ICMP echo request */
    {
      v->icmp_req++;
      oip[ihl] = 0U;                                  /* echo reply */
      oip[ihl + 2U] = 0U; oip[ihl + 3U] = 0U;
      L17_Put16(&oip[ihl + 2U], L17_Csum(&oip[ihl], tot - ihl, 0U));
    }
    else if (ip[9] == 17U && ((((uint16_t)ip[ihl + 2U] << 8) | ip[ihl + 3U]) == L17_UDP_ECHO_PORT))
    {
      uint8_t *u = &oip[ihl];
      uint32_t ulen = tot - ihl, s = 0U;
      v->udp_echo++;
      u[0] = ip[ihl + 2U]; u[1] = ip[ihl + 3U];       /* cong nguon = 7 */
      u[2] = ip[ihl + 0U]; u[3] = ip[ihl + 1U];       /* cong dich = cong nguon cua ben gui */
      L17_Put16(&u[4], (uint16_t)ulen);
      u[6] = 0U; u[7] = 0U;
      /* pseudo header: IP nguon, IP dich, 0x0011, do dai UDP */
      s += ((uint32_t)oip[12] << 8 | oip[13]) + ((uint32_t)oip[14] << 8 | oip[15]);
      s += ((uint32_t)oip[16] << 8 | oip[17]) + ((uint32_t)oip[18] << 8 | oip[19]);
      s += 17U + ulen;
      {
        uint16_t cs = L17_Csum(u, ulen, s);
        L17_Put16(&u[6], (cs == 0U) ? 0xFFFFU : cs);
      }
    }
    else
    {
      v->ignored++;
      return;
    }
    oip[10] = 0U; oip[11] = 0U;
    L17_Put16(&oip[10], L17_Csum(oip, ihl, 0U));      /* checksum header IP */
    if (ip[9] == 1U) { v->icmp_rep++; }
    L17_VEcuSend(c->port, o, (uint16_t)(14U + tot));
    return;
  }
  v->ignored++;
}

/* ---------------- Host (lwIP) gui UDP echo toi ECU ao ---------------- */

static void L17_UdpRecv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
  (void)arg; (void)pcb; (void)port;
  if (p == NULL) return;
  l17_host_echo_rx++;
  l17_host_echo_from = (ip4_addr_get_u32(ip_2_ip4(addr)) >> 24) & 0xFFU;   /* byte cuoi cua IP */
  l17_host_echo_rtt_ms = HAL_GetTick() - s_echoT0;
  pbuf_free(p);
}

static void L17_HostEcho(uint32_t k)
{
  char msg[32] = "L17 host->vECU #";
  struct pbuf *p;
  ip_addr_t dst;
  uint32_t n = 16U, v = ++s_echoSeq, d = 1000000U;

  while (d > v && d > 1U) d /= 10U;
  for (; d > 0U && n < sizeof(msg) - 1U; d /= 10U) { msg[n++] = (char)('0' + (v / d) % 10U); }
  if (s_pcb == NULL) { l17_host_echo_err++; return; }
  p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM);
  if (p == NULL) { l17_host_echo_err++; return; }
  memcpy(p->payload, msg, n);
  IP4_ADDR(ip_2_ip4(&dst), s_vecuCfg[k].ip[0], s_vecuCfg[k].ip[1], s_vecuCfg[k].ip[2], s_vecuCfg[k].ip[3]);
  s_echoT0 = HAL_GetTick();
  if (udp_sendto(s_pcb, p, &dst, L17_UDP_ECHO_PORT) == ERR_OK) l17_host_echo_tx++;
  else l17_host_echo_err++;
  pbuf_free(p);
}

/* ---------------- Frame co dieu huong (management info -> tail tag) ---------------- */

static void L17_SendSteered(uint8_t port)
{
  Eth_BufIdxType idx = 0U;
  uint8 *buf = NULL_PTR;
  uint16 len = 46U;
  EthSwt_MgmtInfoType mi;

  if (EthIf_ProvideTxBuffer(EthIfConf_EthIfController_EthIfCtrl0, L17_ETYPE_TEST, 0U, &idx, &buf, &len) != BUFREQ_OK)
    return;
  memset(buf, 0, 46U);
  memcpy(buf, "L17 steered frame", 17U);
  mi.SwitchIdx = SW0;
  mi.SwitchPortIdx = port;
  /* SWS: tang tren goi EthIf_SetSwitchMgmtInfo -> EthSwt_SetMgmtInfo. O day goi thang EthSwt. */
  (void)EthSwt_SetMgmtInfo(0U, idx, &mi);
  (void)EthIf_Transmit(EthIfConf_EthIfController_EthIfCtrl0, idx, L17_ETYPE_TEST, FALSE, 46U, s_bcast);
}

/* ---------------- Lenh ---------------- */

static void L17_SetLearningAll(EthSwt_MacLearningType m)
{
  uint8_t p;
  for (p = 0; p < ETHSWT_NUM_PORTS; p++) (void)EthSwt_SetMacLearningMode(SW0, p, m);
}

static void L17_Mirror(uint8_t watched, uint8_t capture)
{
  EthSwt_PortMirrorCfgType mc;
  mc.TrafficDirectionIngressBitMask = (uint8)(1U << watched);
  mc.TrafficDirectionEgressBitMask  = (uint8)(1U << watched);
  mc.CapturePortIdx = capture;
  mc.MirroringPacketDivider = 1U;
  if (EthSwt_WritePortMirrorConfiguration(SW0, &mc) == E_OK)
    (void)EthSwt_SetPortMirrorState(SW0, PORT_MIRRORING_ENABLED);
}

static void L17_Observe(boolean withLink)
{
  const EthSwt_Lsn_DiagType *d = EthSwt_Lsn_GetDiag();
  const TcpIp_Lsn_DiagType *td = TcpIp_Lsn_GetDiag();
  EthSM_NetworkModeStateType st = ETHSM_STATE_OFFLINE;
  EthSwt_Lsn_ArlViewType av;
  uint32_t ip = td->ipAddr, n = 0U, i, j;

  (void)EthSM_GetCurrentInternalMode(0U, &st);
  l17_ethsm_state = (uint32_t)st;
  l17_ip[0] = (uint8_t)(ip & 0xFFU);
  l17_ip[1] = (uint8_t)((ip >> 8) & 0xFFU);
  l17_ip[2] = (uint8_t)((ip >> 16) & 0xFFU);
  l17_ip[3] = (uint8_t)((ip >> 24) & 0xFFU);

  for (i = 0; i < ETHSWT_NUM_PORTS; i++)
  {
    l17_port[i].mode    = d->portMode[i];
    l17_port[i].rx      = d->port[i].rxFrames;
    l17_port[i].tx      = d->port[i].txFrames;
    l17_port[i].rx_drop = d->port[i].rxDropped;
    l17_port[i].tx_drop = d->port[i].txDropped;
    l17_port[i].mirror  = d->port[i].txMirror;
    l17_port[i].learn   = d->learning[i];
    l17_host_rx_from[i] = d->hostRxFromPort[i];
    if (withLink)
    {
      EthTrcv_LinkStateType ls = ETHTRCV_LINK_STATE_DOWN;
      (void)EthSwt_GetLinkState(SW0, (uint8)i, &ls);   /* P1: doc PHY qua MDIO */
      l17_port[i].link = (ls == ETHTRCV_LINK_STATE_ACTIVE) ? 1U : 0U;
    }
  }
  for (i = 0; i < ETHSWT_ARL_SIZE; i++)
  {
    if (EthSwt_Lsn_GetArlEntry((uint8)i, &av) == TRUE)
    {
      for (j = 0; j < 6U; j++) l17_arl[n].mac[j] = av.entry.MacAddr[j];
      l17_arl[n].vid = av.entry.VlanId;
      l17_arl[n].port = av.entry.SwitchPort;
      l17_arl[n].is_static = av.isStatic;
      l17_arl[n].age_s = av.ageS;
      n++;
    }
  }
  l17_arl_used = n;
  for (; n < ETHSWT_ARL_SIZE; n++)
  {
    for (j = 0; j < 6U; j++) l17_arl[n].mac[j] = 0U;
    l17_arl[n].vid = 0U; l17_arl[n].port = 0xFFU; l17_arl[n].is_static = 0U; l17_arl[n].age_s = 0U;
  }
  l17_known_uc = d->knownUnicast;
  l17_unknown_uc = d->unknownUnicast;
  l17_flood_bcmc = d->bcMcFlood;
  l17_filtered = d->filteredSamePort;
  l17_host_filtered = d->hostFiltered;
  l17_learned = d->learned;
  l17_moved = d->moved;
  l17_aged = d->agedOut;
  l17_arl_full = d->arlFull;
  l17_aging_s = d->agingTimeS;
  l17_mirrored = d->mirrored;
  l17_mirror_on = d->mirrorEnabled;
  l17_steered = d->steered;
  l17_queued = d->queued;
  l17_queue_full = d->queueFull;
  l17_last_mgmt_port = d->lastRxMgmtInfo.SwitchPortIdx;
  l17_last_tail_tag = d->lastRxTailTag;
}

void L17_Init(void)
{
  uint8_t p;

  App_SetNetworkStackRunning(false);
  (void)HAL_ETH_Stop(&heth);

  BswStack_Init(BSWSTACK_LEVEL_ETHSM);       /* Eth, EthTrcv, EthIf, TcpIp, EthSM, ComM */
  EthIf_SetTestHooks(NULL_PTR, NULL_PTR);
  EthIf_SetLinkHook(NULL_PTR);

  EthSwt_Init(&EthSwt_Config);                /* sau Eth_Init: can MAC host va bo loc Eth */
  EthIf_Lsn_SetSwitchHooks(EthSwt_Lsn_GetEthIfHooks());   /* "EthIfSwitch": EthIf so huu EthSwt */
  (void)EthSwt_Lsn_AttachPort(P_A, L17_VEcuRx);
  (void)EthSwt_Lsn_AttachPort(P_B, L17_VEcuRx);
  EthSwt_Lsn_SetFrameHook(L17_FrameHook);
  EthSwt_Lsn_SetAgingTime(30U);               /* ngan de quan sat (802.1D mac dinh 300 s) */
  for (p = 0; p < ETHSWT_NUM_PORTS; p++)      /* giong EthIf_StartAllPorts */
    (void)EthSwt_SetSwitchPortMode(SW0, p, ETH_MODE_ACTIVE);

  if (s_pcb == NULL)
  {
    s_pcb = udp_new();
    if (s_pcb != NULL)
    {
      if (udp_bind(s_pcb, IP_ADDR_ANY, L17_HOST_UDP_PORT) == ERR_OK) udp_recv(s_pcb, L17_UdpRecv, NULL);
      else { udp_remove(s_pcb); s_pcb = NULL; }
    }
  }
  (void)ComM_RequestComMode(ComMConf_ComMUser_App, COMM_FULL_COMMUNICATION);
  s_tickObs = s_tickLink = HAL_GetTick();
  L17_Observe(TRUE);
}

void L17_MainFunction(void)
{
  uint8_t a = (uint8_t)l17_arg, a2 = (uint8_t)l17_arg2;
  uint8_t mac[6];
  uint32_t i;

  for (i = 0; i < 6U; i++) mac[i] = l17_static_mac[i];
  switch (l17_cmd)
  {
    case 1: (void)EthSwt_SetSwitchPortMode(SW0, a, ETH_MODE_DOWN); break;
    case 2: (void)EthSwt_SetSwitchPortMode(SW0, a, ETH_MODE_ACTIVE); break;
    case 3:
      l17_learning = (l17_learning != 0U) ? 0U : 1U;
      L17_SetLearningAll((l17_learning != 0U) ? ETHSWT_MACLEARNING_HWENABLED : ETHSWT_MACLEARNING_HWDISABLED);
      break;
    case 4: EthSwt_Lsn_ClearArl(FALSE); break;
    case 5: (void)EthSwt_Lsn_AddStaticEntry(mac, ETHSWT_DEFAULT_VID, a); break;
    case 6: L17_Mirror(a, a2); break;
    case 7: (void)EthSwt_SetPortMirrorState(SW0, PORT_MIRRORING_DISABLED); break;
    case 8: L17_HostEcho(0U); break;
    case 9: L17_HostEcho(1U); break;
    case 10: L17_SendSteered(a); break;
    case 11: if (a == P_A || a == P_B) L17_VEcuGarp((a == P_A) ? 0U : 1U); break;
    case 12: L17_ForwardSelfTest(); break;
    case 13: (void)EthSwt_EnableVlan(SW0, a, ETHSWT_DEFAULT_VID, FALSE); break;
    case 14: (void)EthSwt_EnableVlan(SW0, a, ETHSWT_DEFAULT_VID, TRUE); break;
    case 15: EthSwt_Lsn_SetAgingTime((uint16)l17_arg); break;
    case 16: (void)EthSwt_StoreConfiguration(SW0); break;
    case 17: (void)EthSwt_ResetConfiguration(SW0); break;
    case 18:
    {
      uint8 sw = 0U, port = 0xFFU;
      l17_lookup_port = (EthSwt_GetPortMacAddr(mac, &sw, &port) == E_OK) ? port : 0xFFU;
      break;
    }
    case 19:
      EthSwt_Lsn_ResetCounters();
      memset((void *)l17_vecu, 0, sizeof(l17_vecu));
      l17_host_echo_tx = l17_host_echo_rx = l17_host_echo_err = 0;
      l17_fwd_ok = l17_fwd_bad = l17_live_ok = l17_live_bad = 0;
      break;
    default: break;
  }
  l17_cmd = 0;

  BswStack_MainFunction();             /* EthIf Rx/Tx (frame di qua switch), TcpIp, EthSM, ComM */
  EthSwt_MainFunction();               /* hang doi noi bo + lao hoa ARL */

  if (HAL_GetTick() - s_tickObs >= 250U)
  {
    boolean link = (HAL_GetTick() - s_tickLink >= 1000U) ? TRUE : FALSE;
    s_tickObs = HAL_GetTick();
    if (link) s_tickLink = s_tickObs;
    L17_Observe(link);
  }
}
