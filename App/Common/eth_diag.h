/*
 * eth_diag.h - Bien chan doan Ethernet dung chung cho moi bai.
 * Dua cac bien dbg_* vao Live Expressions khi debug.
 */
#ifndef ETH_DIAG_H
#define ETH_DIAG_H

#include <stdint.h>

extern volatile uint32_t dbg_phy_addr;   /* dia chi PHY tim duoc (0..31), 0xFF = khong tim thay */
extern volatile uint32_t dbg_phy_id1;    /* LAN8720: 0x0007 */
extern volatile uint32_t dbg_phy_id2;    /* LAN8720: 0xC0Fx (LAN8742A: 0xC13x) */
extern volatile uint32_t dbg_link_up;    /* 1 = da cam cap va link len */
extern volatile uint32_t dbg_has_ip;     /* 1 = DHCP da cap IP */
extern volatile uint8_t  dbg_ip[4];      /* dia chi IP hien tai */
extern volatile int32_t  dbg_link_state; /* 1=LINK_DOWN, 2=100M FD, 3=100M HD, 4=10M FD, 5=10M HD, 6=AUTONEG chua xong */
extern volatile uint32_t dbg_bcr;        /* reg 0  BCR: bit12 = auto-neg enable, bit11 = power down */
extern volatile uint32_t dbg_bsr;        /* reg 1  BSR: bit2 = link, bit5 = auto-neg complete */
extern volatile uint32_t dbg_physcsr;    /* reg 31 PHYSCSR: bit12 = autodone, bit[4:2] = toc do */

void EthDiag_Init(void);
void EthDiag_MainFunction(void);

/* Dia chi PHY ma driver lan8742 tim thay, 0xFF neu chua khoi tao */
uint8_t EthDiag_PhyAddr(void);

#endif /* ETH_DIAG_H */
