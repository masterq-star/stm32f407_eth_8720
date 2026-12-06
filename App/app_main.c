/*
 * app_main.c - Chay lwIP, bien chan doan, va bai thuc hanh duoc chon bang LESSON_ID.
 */
#include "app_main.h"
#include "lesson_select.h"
#include "lesson.h"
#include "eth_diag.h"
#include "lwip.h"
#include <stddef.h>

#include "L01_Mdio/l01_mdio.h"
#include "L02_Autoneg/l02_autoneg.h"
#include "L03_Dma/l03_dma.h"
#include "L04_Offload/l04_offload.h"
#include "L05_Packets/l05_packets.h"
#include "L06_UdpTcp/l06_udptcp.h"
#include "L07_Dhcp/l07_dhcp.h"
#include "L08_EthDrv/l08_ethdrv.h"
#include "L09_EthTrcv/l09_ethtrcv.h"
#include "L10_EthIf/l10_ethif.h"
#include "L11_EthSmComM/l11_ethsmcomm.h"
#include "L12_SoAdPduR/l12_soadpdur.h"
#include "L17_EthSwt/l17_ethswt.h"
#include "L13_Vlan/l13_vlan.h"
#include "L14_SomeIp/l14_someip.h"
#include "L15_Doip/l15_doip.h"
#include "L16_NmTsyn/l16_nmtsyn.h"

/* Bang dang ky bai: them bai moi = them 1 dong o day */
static const Lesson_t LESSONS[] =
{
  { 1, "MAC, PHY, RMII va MDIO",               L01_Init, L01_MainFunction },
  { 2, "Auto-negotiation va trang thai link",  L02_Init, L02_MainFunction },
  { 3, "DMA descriptor cua ETH",               L03_Init, L03_MainFunction },
  { 4, "Offload checksum va bo loc MAC",       L04_Init, L04_MainFunction },
  { 5, "Khung Ethernet II, ARP, IPv4, ICMP",   L05_Init, L05_MainFunction },
  { 6, "UDP va TCP voi lwIP raw API",          L06_Init, L06_MainFunction },
  { 7, "DHCP, IP tinh va xu ly rot link",      L07_Init, L07_MainFunction },
  /* 8..12: kien truc AUTOSAR (Bsw/) */
  { 8, "Eth Driver (MCAL) tu viet",            L08_Init, L08_MainFunction },
  { 9, "EthTrcv cho LAN8720A",                 L09_Init, L09_MainFunction },
  { 10, "EthIf va lwIP tren chong Bsw",        L10_Init, L10_MainFunction },
  { 11, "EthSM va ComM",                       L11_Init, L11_MainFunction },
  { 12, "SoAd va PduR",                        L12_Init, L12_MainFunction },
  { 17, "EthSwt: switch Ethernet (switch mem)", L17_Init, L17_MainFunction },  /* thuoc phan B, danh so 17 de khong doi so bai cu */
  { 13, "VLAN 802.1Q",                         L13_Init, L13_MainFunction },
  { 14, "SOME/IP va SOME/IP-SD",               L14_Init, L14_MainFunction },
  { 15, "DoIP (ISO 13400-2)",                  L15_Init, L15_MainFunction },
  { 16, "UdpNm va EthTSyn (gPTP)",             L16_Init, L16_MainFunction },
};

static const Lesson_t *s_lesson = NULL;
static bool s_bgPolling = true;

volatile uint32_t app_lesson_id = 0;   /* xem trong Live Expressions de biet bai nao dang chay */

void App_SetNetworkStackRunning(bool enable)
{
  s_bgPolling = enable;
}

void App_Init(void)
{
  EthDiag_Init();

  for (size_t i = 0; i < sizeof(LESSONS) / sizeof(LESSONS[0]); i++)
  {
    if (LESSONS[i].id == LESSON_ID)
    {
      s_lesson = &LESSONS[i];
    }
  }

  if (s_lesson != NULL)
  {
    app_lesson_id = s_lesson->id;
    s_lesson->init();
  }
}

void App_MainFunction(void)
{
  if (s_bgPolling)
  {
    /* NO_SYS=1: bat buoc goi lien tuc de nhan goi, chay timer (DHCP, ARP) va kiem tra link */
    MX_LWIP_Process();
    EthDiag_MainFunction();
  }

  if (s_lesson != NULL)
  {
    s_lesson->mainFunction();
  }
}
