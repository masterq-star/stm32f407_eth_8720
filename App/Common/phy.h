/*
 * phy.h - Doc/ghi thanh ghi PHY dung chung tu bai 2 tro di.
 * Ben trong goi HAL_ETH_ReadPHYRegister (cung lam viec nhu Mii_Read ban viet o bai 1).
 * Muon dung ham cua minh: thay than ham trong phy.c bang Mii_Read / Mii_Write.
 */
#ifndef PHY_H
#define PHY_H

#include <stdint.h>

/* So thanh ghi chuan IEEE 802.3 Clause 22 va rieng cua LAN8720A */
#define PHYREG_BCR      0U   /* Basic Control */
#define PHYREG_BSR      1U   /* Basic Status */
#define PHYREG_ID1      2U
#define PHYREG_ID2      3U
#define PHYREG_ANAR     4U   /* Auto-Neg Advertisement: ta quang ba gi */
#define PHYREG_ANLPAR   5U   /* Auto-Neg Link Partner Ability: doi phuong quang ba gi */
#define PHYREG_ANER     6U   /* Auto-Neg Expansion */
#define PHYREG_SMR     18U   /* Special Modes */
#define PHYREG_PHYSCSR 31U   /* PHY Special Control/Status */

/* Tra ve 0 neu OK, -1 neu loi hoac PHY chua khoi tao */
int Phy_Read(uint8_t reg, uint16_t *val);
int Phy_Write(uint8_t reg, uint16_t val);

#endif /* PHY_H */
