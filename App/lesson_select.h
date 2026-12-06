/*
 * lesson_select.h - Chon bai thuc hanh dang chay tren mach.
 *
 * Doi LESSON_ID roi build + nap lai. Danh sach bai: xem bang LESSONS[] trong app_main.c
 * hoac docs/index.html.
 *   0 = chi chay lwIP + bien chan doan (khong bai nao)
 *   1 = Bai 01: MDIO tu viet (Mii_Read / Mii_Write)
 *   2 = Bai 02: auto-negotiation, ep toc do, duplex mismatch
 *   3 = Bai 03: quan sat vong DMA descriptor Rx/Tx
 *   4 = Bai 04: offload checksum, bo loc MAC, bo dem MMC
 *   5 = Bai 05: Ethernet II, ARP, IPv4, ICMP; tu tra loi ARP/ping cho .111
 *   6 = Bai 06: UDP echo (5000) va TCP echo (5001) voi lwIP raw API
 *   7 = Bai 07: DHCP, lease, IP tinh, xu ly rut/cam cap
 *   8 = Bai 08: Eth driver tu viet (Bsw/Mcal/Eth), tam dung lwIP
 *   9 = Bai 09: EthTrcv cho LAN8720A (Bsw/Ecual/EthTrcv)
 *  10 = Bai 10: EthIf
 *  11 = Bai 11: EthSM va ComM
 *  12 = Bai 12: SoAd va PduR
 *  13 = Bai 13: VLAN 802.1Q, chen tag bang phan mem, loopback MAC
 *  14 = Bai 14: SOME/IP server + SOME/IP-SD (UDP 30509 / 30490)
 *  15 = Bai 15: DoIP entity (UDP/TCP 13400)
 *  16 = Bai 16: UdpNm thu nho + dong ho PTP phan cung
 *  17 = Bai 17: EthSwt - switch mem 4 cong + 2 ECU ao (.112/.113) (thuoc phan B, hoc sau bai 12)
 */
#ifndef LESSON_SELECT_H
#define LESSON_SELECT_H

#define LESSON_ID   1

#endif /* LESSON_SELECT_H */
