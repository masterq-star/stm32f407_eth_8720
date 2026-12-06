/*
 * l12_soadpdur.c - Bai 12: ung dung "Com" gui/nhan PDU qua PduR -> SoAd -> TcpIp -> EthIf -> Eth.
 * Ly thuyet: docs/lesson12-soad-pdur.html, muc 9 la bai tap. Cong cu PC: tools/lesson12_soad.py
 *
 * L12_Init gianh khoi ETH va dung chong Bsw muc SOAD (Eth..TcpIp, EthSM, ComM, SoAd, PduR), roi:
 *   ComM_RequestComMode(User App, FULL)   -> mang len (giong bai 11)
 *   SoAd_OpenSoCon(UDP 50012), SoAd_OpenSoCon(TCP 50013) -> mo khi TcpIp bao co IP
 *
 * Bang dinh tuyen (Bsw/Services/PduR/PduR_Cfg.c, SoAd_Cfg.c):
 *   UDP PDU 0x100 -> Com UdpCmd -> ung dung tra "ECHO:<du lieu>" qua UDP PDU 0x101
 *   UDP PDU 0x200 -> gateway -> TCP PDU 0x201 (+ ban sao cho Com GwCopy)
 *   TCP PDU 0x300 -> Com TcpCmd -> ung dung tra "ECHO:<du lieu>" qua TCP PDU 0x301
 *   TCP PDU 0x400 -> gateway -> UDP PDU 0x401
 *   Lenh 1        -> Com UdpStatus -> UDP PDU 0x500 (bo dem dang text)
 *
 * Bien xem trong Live Expressions:
 *   l12_socon_udp, l12_socon_tcp : che do SoCon: 0 ONLINE, 1 RECONNECT, 2 OFFLINE
 *   l12_mode_changes             : so lan SoAd bao SoConModeChg
 *   l12_ethsm_state, l12_tcpip_state, l12_ip[4] : nhu bai 11
 *   l12_udp_cmd_rx, l12_tcp_cmd_rx, l12_gw_copy_rx : PDU Com nhan theo tung Rx PDU
 *   l12_last_rx[32]              : du lieu PDU cuoi cung Com nhan (text)
 *   l12_echo_tx, l12_echo_fail   : PduR_ComTransmit tra loi thanh cong / that bai
 *   l12_txconf_udp, l12_txconf_tcp, l12_txconf_status : Com_TxConfirmation theo Tx PDU
 *   l12_soad_rx_pdus, l12_soad_unknown, l12_soad_hdr_err, l12_soad_filter_drop, l12_soad_tcp_seg
 *   l12_pdur_gw_ok, l12_pdur_gw_fail : gateway PduR (SoAd_IfTransmit dich OK / loi)
 *   l12_auto_status              : 1 = gui PDU trang thai moi 2 s (khi UDP SoCon ONLINE)
 *   l12_hdr_ok, l12_hdr_bad      : bai 12.4 - L12_ParseHeader so voi SoAd (lenh 6)
 *
 * l12_cmd (ghi so, tu ve 0 khi xong):
 *   1 = gui 1 PDU trang thai (UDP 0x500)
 *   2 = SoAd_CloseSoCon(TCP)    3 = SoAd_OpenSoCon(TCP)
 *   4 = SoAd_CloseSoCon(UDP)    5 = SoAd_OpenSoCon(UDP)
 *   6 = chay tu kiem tra bai 12.4 (giai ma header PDU)
 *   7 = ComM user App: NO_COMMUNICATION    8 = ComM user App: FULL_COMMUNICATION
 *   9 = xoa bo dem
 */
#include "l12_soadpdur.h"
#include "app_main.h"
#include "main.h"
#include "BswStack.h"
#include "EthIf.h"
#include "TcpIp.h"
#include "EthSM.h"
#include "ComM.h"
#include "SoAd.h"
#include "PduR.h"
#include <string.h>
#include <stdio.h>

#define L12_UDP   SoAdConf_SoAdSocketConnection_UdpSoCon
#define L12_TCP   SoAdConf_SoAdSocketConnection_TcpSoCon

extern ETH_HandleTypeDef heth;

volatile uint32_t l12_socon_udp = 2, l12_socon_tcp = 2, l12_mode_changes = 0;
volatile uint32_t l12_ethsm_state = 0, l12_tcpip_state = 2;
volatile uint8_t  l12_ip[4];
volatile uint32_t l12_udp_cmd_rx = 0, l12_tcp_cmd_rx = 0, l12_gw_copy_rx = 0;
volatile char     l12_last_rx[32];
volatile uint32_t l12_echo_tx = 0, l12_echo_fail = 0;
volatile uint32_t l12_txconf_udp = 0, l12_txconf_tcp = 0, l12_txconf_status = 0;
volatile uint32_t l12_soad_rx_pdus = 0, l12_soad_unknown = 0, l12_soad_hdr_err = 0;
volatile uint32_t l12_soad_filter_drop = 0, l12_soad_tcp_seg = 0;
volatile uint32_t l12_pdur_gw_ok = 0, l12_pdur_gw_fail = 0;
volatile uint32_t l12_auto_status = 0;
volatile uint32_t l12_hdr_ok = 0, l12_hdr_bad = 0;
volatile uint32_t l12_cmd = 0;

static uint32_t s_tickObs = 0U, s_tickStatus = 0U;

/* ===================== BAI 12.4: giai ma header PDU cua SoAd ===================== */

/* Header PDU (SoAdPduHeaderEnable = TRUE): 8 byte, BIG ENDIAN
 *   byte 0..3 = PDU ID, byte 4..7 = do dai du lieu (khong gom 8 byte header).
 * Tra 1 va dien *id, *plen neu len >= 8; tra 0 neu chua du 8 byte. */
static int L12_ParseHeader(const uint8_t *buf, uint32_t len, uint32_t *id, uint32_t *plen)
{
  /* TODO */
  (void)buf; (void)len; (void)id; (void)plen;
  return 0;
}

/* ============================================================================================== */

static void L12_HeaderSelfTest(void)
{
  static const uint8_t v[][9] =
  {
    { 8, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x05 },   /* ID 0x100, len 5 */
    { 8, 0x12, 0x34, 0x56, 0x78, 0x00, 0x00, 0x01, 0x00 },   /* ID 0x12345678, len 256 */
    { 8, 0xFF, 0xFF, 0xFF, 0xFF, 0x80, 0x00, 0x00, 0x01 },   /* ca bit cao */
    { 8, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00 },   /* PDU rong (len 0) van hop le */
    { 7, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00 },   /* chi 7 byte: chua du header */
  };
  uint32_t k;

  l12_hdr_ok = l12_hdr_bad = 0;
  for (k = 0; k < sizeof(v) / sizeof(v[0]); k++)
  {
    uint32_t i1 = 0, l1 = 0, i2 = 0, l2 = 0;
    int r1 = L12_ParseHeader(&v[k][1], v[k][0], &i1, &l1);
    int r2 = (SoAd_Lsn_DecodeHeader(&v[k][1], v[k][0], &i2, &l2) == E_OK) ? 1 : 0;
    if (r1 == r2 && (r1 == 0 || (i1 == i2 && l1 == l2))) l12_hdr_ok++;
    else l12_hdr_bad++;
  }
}

/* ---------------- "Com" cua bai hoc: nhan PDU tu PduR ---------------- */

static void L12_SaveText(const PduInfoType *pi)
{
  uint32_t i, n = (pi->SduLength < sizeof(l12_last_rx) - 1U) ? pi->SduLength : sizeof(l12_last_rx) - 1U;
  for (i = 0; i < n; i++) l12_last_rx[i] = (char)pi->SduDataPtr[i];
  l12_last_rx[n] = '\0';
}

static void L12_Echo(PduIdType txPdu, const PduInfoType *pi)
{
  uint8_t out[5 + 64];
  PduInfoType o;
  uint32_t n = (pi->SduLength < 64U) ? pi->SduLength : 64U;

  memcpy(out, "ECHO:", 5U);
  memcpy(&out[5], pi->SduDataPtr, n);     /* SduDataPtr chi hop le trong callback: chep truoc */
  o.SduDataPtr = out;
  o.MetaDataPtr = NULL_PTR;
  o.SduLength = (PduLengthType)(5U + n);
  if (PduR_ComTransmit(txPdu, &o) == E_OK) l12_echo_tx++;
  else l12_echo_fail++;
}

static void L12_ComRx(PduIdType RxPduId, const PduInfoType *PduInfoPtr)
{
  L12_SaveText(PduInfoPtr);
  switch (RxPduId)
  {
    case PduRConf_ComRx_UdpCmd: l12_udp_cmd_rx++; L12_Echo(PduRConf_ComTx_UdpEcho, PduInfoPtr); break;
    case PduRConf_ComRx_TcpCmd: l12_tcp_cmd_rx++; L12_Echo(PduRConf_ComTx_TcpEcho, PduInfoPtr); break;
    case PduRConf_ComRx_GwCopy: l12_gw_copy_rx++; break;
    default: break;
  }
}

static void L12_ComTxConf(PduIdType TxPduId, Std_ReturnType result)
{
  if (result != E_OK) return;
  if (TxPduId == PduRConf_ComTx_UdpEcho) l12_txconf_udp++;
  else if (TxPduId == PduRConf_ComTx_TcpEcho) l12_txconf_tcp++;
  else if (TxPduId == PduRConf_ComTx_UdpStatus) l12_txconf_status++;
}

static void L12_ModeChg(SoAd_SoConIdType SoConId, SoAd_SoConModeType Mode)
{
  l12_mode_changes++;
  if (SoConId == L12_UDP) l12_socon_udp = (uint32_t)Mode;
  else if (SoConId == L12_TCP) l12_socon_tcp = (uint32_t)Mode;
}

static void L12_SendStatus(void)
{
  char txt[96];
  PduInfoType o;
  int n = snprintf(txt, sizeof(txt), "udp=%lu tcp=%lu gw=%lu unk=%lu hdr=%lu",
                   (unsigned long)l12_udp_cmd_rx, (unsigned long)l12_tcp_cmd_rx,
                   (unsigned long)l12_pdur_gw_ok, (unsigned long)l12_soad_unknown,
                   (unsigned long)l12_soad_hdr_err);
  if (n < 0) return;
  o.SduDataPtr = (uint8 *)txt;
  o.MetaDataPtr = NULL_PTR;
  o.SduLength = (PduLengthType)((n < (int)sizeof(txt)) ? n : (int)sizeof(txt) - 1);
  (void)PduR_ComTransmit(PduRConf_ComTx_UdpStatus, &o);
}

static void L12_Observe(void)
{
  const SoAd_Lsn_DiagType *sd = SoAd_Lsn_GetDiag();
  const PduR_Lsn_DiagType *pd = PduR_Lsn_GetDiag();
  const TcpIp_Lsn_DiagType *td = TcpIp_Lsn_GetDiag();
  EthSM_NetworkModeStateType st = ETHSM_STATE_OFFLINE;
  uint32_t ip = td->ipAddr;

  (void)EthSM_GetCurrentInternalMode(0U, &st);
  l12_ethsm_state = (uint32_t)st;
  l12_tcpip_state = (uint32_t)td->state;
  l12_ip[0] = (uint8_t)(ip & 0xFFU);
  l12_ip[1] = (uint8_t)((ip >> 8) & 0xFFU);
  l12_ip[2] = (uint8_t)((ip >> 16) & 0xFFU);
  l12_ip[3] = (uint8_t)((ip >> 24) & 0xFFU);
  l12_socon_udp = (uint32_t)sd->mode[L12_UDP];
  l12_socon_tcp = (uint32_t)sd->mode[L12_TCP];
  l12_soad_rx_pdus = sd->rxPdus;
  l12_soad_unknown = sd->rxUnknownId;
  l12_soad_hdr_err = sd->rxHdrErrors;
  l12_soad_filter_drop = sd->rxFilterDrop;
  l12_soad_tcp_seg = sd->rxTcpSegments;
  l12_pdur_gw_ok = pd->gwForwarded;
  l12_pdur_gw_fail = pd->gwFailed;
}

void L12_Init(void)
{
  App_SetNetworkStackRunning(false);
  (void)HAL_ETH_Stop(&heth);

  BswStack_Init(BSWSTACK_LEVEL_SOAD);
  EthIf_SetTestHooks(NULL_PTR, NULL_PTR);
  EthIf_SetLinkHook(NULL_PTR);
  PduR_SetComHooks(L12_ComRx, L12_ComTxConf);
  SoAd_SetSoConModeChgHook(L12_ModeChg);

  (void)ComM_RequestComMode(ComMConf_ComMUser_App, COMM_FULL_COMMUNICATION);
  (void)SoAd_OpenSoCon(L12_UDP);
  (void)SoAd_OpenSoCon(L12_TCP);
  s_tickObs = s_tickStatus = HAL_GetTick();
  L12_Observe();
}

void L12_MainFunction(void)
{
  switch (l12_cmd)
  {
    case 1: L12_SendStatus(); break;
    case 2: (void)SoAd_CloseSoCon(L12_TCP, FALSE); break;
    case 3: (void)SoAd_OpenSoCon(L12_TCP); break;
    case 4: (void)SoAd_CloseSoCon(L12_UDP, FALSE); break;
    case 5: (void)SoAd_OpenSoCon(L12_UDP); break;
    case 6: L12_HeaderSelfTest(); break;
    case 7: (void)ComM_RequestComMode(ComMConf_ComMUser_App, COMM_NO_COMMUNICATION); break;
    case 8: (void)ComM_RequestComMode(ComMConf_ComMUser_App, COMM_FULL_COMMUNICATION); break;
    case 9:
      l12_udp_cmd_rx = l12_tcp_cmd_rx = l12_gw_copy_rx = 0;
      l12_echo_tx = l12_echo_fail = 0;
      l12_txconf_udp = l12_txconf_tcp = l12_txconf_status = 0;
      l12_hdr_ok = l12_hdr_bad = 0;
      break;
    default: break;
  }
  l12_cmd = 0;

  BswStack_MainFunction();             /* + SoAd_MainFunction moi 10 ms */

  if (l12_auto_status != 0U && HAL_GetTick() - s_tickStatus >= 2000U)
  {
    s_tickStatus = HAL_GetTick();
    if (l12_socon_udp == (uint32_t)SOAD_SOCON_ONLINE) L12_SendStatus();
  }
  if (HAL_GetTick() - s_tickObs >= 100U)
  {
    s_tickObs = HAL_GetTick();
    L12_Observe();
  }
}
