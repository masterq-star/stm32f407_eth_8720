/*
 * eth_diag.c - Doc trang thai ETH/PHY qua HAL de doi chieu voi code tu viet trong cac bai.
 */
#include "eth_diag.h"
#include "main.h"
#include "lwip/netif.h"
#include "lwip/dhcp.h"
#include "lan8742.h"

extern struct netif gnetif;
extern ETH_HandleTypeDef heth;
extern lan8742_Object_t LAN8742;

volatile uint32_t dbg_phy_addr   = 0xFF;
volatile uint32_t dbg_phy_id1    = 0;
volatile uint32_t dbg_phy_id2    = 0;
volatile uint32_t dbg_link_up    = 0;
volatile uint32_t dbg_has_ip     = 0;
volatile uint8_t  dbg_ip[4]      = {0};
volatile int32_t  dbg_link_state = 0;
volatile uint32_t dbg_bcr        = 0;
volatile uint32_t dbg_bsr        = 0;
volatile uint32_t dbg_physcsr    = 0;

static uint32_t s_tick = 0;

uint8_t EthDiag_PhyAddr(void)
{
  return LAN8742.Is_Initialized ? (uint8_t)LAN8742.DevAddr : 0xFFU;
}

void EthDiag_Init(void)
{
  /* Doc thanh ghi ID cua PHY qua MDIO de chac chan MDC/MDIO hoat dong */
  if (LAN8742.Is_Initialized)
  {
    uint32_t val = 0;
    dbg_phy_addr = LAN8742.DevAddr;
    if (HAL_ETH_ReadPHYRegister(&heth, LAN8742.DevAddr, LAN8742_PHYI1R, &val) == HAL_OK) dbg_phy_id1 = val;
    if (HAL_ETH_ReadPHYRegister(&heth, LAN8742.DevAddr, LAN8742_PHYI2R, &val) == HAL_OK) dbg_phy_id2 = val;
  }
}

void EthDiag_MainFunction(void)
{
  dbg_link_up = netif_is_link_up(&gnetif) ? 1U : 0U;
  dbg_has_ip  = dhcp_supplied_address(&gnetif) ? 1U : 0U;
  {
    uint32_t ip = ip4_addr_get_u32(netif_ip4_addr(&gnetif));
    dbg_ip[0] = (uint8_t)(ip);       dbg_ip[1] = (uint8_t)(ip >> 8);
    dbg_ip[2] = (uint8_t)(ip >> 16); dbg_ip[3] = (uint8_t)(ip >> 24);
  }

  /* Moi 500 ms doc thanh ghi trang thai PHY de chan doan link */
  if (LAN8742.Is_Initialized && (HAL_GetTick() - s_tick >= 500U))
  {
    uint32_t v = 0;
    s_tick = HAL_GetTick();
    dbg_link_state = LAN8742_GetLinkState(&LAN8742);
    if (HAL_ETH_ReadPHYRegister(&heth, LAN8742.DevAddr, LAN8742_BCR, &v) == HAL_OK) dbg_bcr = v;
    if (HAL_ETH_ReadPHYRegister(&heth, LAN8742.DevAddr, LAN8742_BSR, &v) == HAL_OK) dbg_bsr = v;
    if (HAL_ETH_ReadPHYRegister(&heth, LAN8742.DevAddr, LAN8742_PHYSCSR, &v) == HAL_OK) dbg_physcsr = v;
  }
}
