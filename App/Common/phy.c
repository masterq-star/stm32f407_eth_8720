/*
 * phy.c - Truy cap thanh ghi PHY qua HAL, dung dia chi PHY ma driver lan8742 tim thay.
 */
#include "phy.h"
#include "main.h"
#include "lan8742.h"

extern ETH_HandleTypeDef heth;
extern lan8742_Object_t LAN8742;

int Phy_Read(uint8_t reg, uint16_t *val)
{
  uint32_t v = 0;
  if (!LAN8742.Is_Initialized) return -1;
  if (HAL_ETH_ReadPHYRegister(&heth, LAN8742.DevAddr, reg, &v) != HAL_OK) return -1;
  *val = (uint16_t)v;
  return 0;
}

int Phy_Write(uint8_t reg, uint16_t val)
{
  if (!LAN8742.Is_Initialized) return -1;
  return (HAL_ETH_WritePHYRegister(&heth, LAN8742.DevAddr, reg, val) == HAL_OK) ? 0 : -1;
}
