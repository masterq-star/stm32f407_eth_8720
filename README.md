# Học Ethernet trong AUTOSAR · STM32F407VET6 + LAN8720A

```
Core/ LWIP/ Drivers/ Middlewares/   CubeMX sinh ra: chỉ sửa trong /* USER CODE */
App/
  lesson_select.h        #define LESSON_ID  -> chọn bài chạy trên mạch
  app_main.c/.h          App_Init / App_MainFunction (main.c chỉ gọi 2 hàm này)
  Common/eth_diag.c/.h   biến dbg_* để xem trong Live Expressions
  Common/phy.c/.h        Phy_Read / Phy_Write dùng chung từ bài 2
  Lessons/lesson.h       interface chung của mỗi bài
  Lessons/L01_Mdio/      bài 01: tự viết Mii_Read / Mii_Write
  Lessons/L02_Autoneg/   bài 02: auto-negotiation, ép tốc độ, duplex mismatch
  Lessons/L03_Dma/       bài 03: quan sát vòng DMA descriptor Rx/Tx
  Lessons/L04_Offload/   bài 04: offload checksum, bộ lọc MAC, bộ đếm MMC
  Lessons/L05_Packets/   bài 05: Ethernet II, ARP, IPv4, ICMP; tự trả lời ARP/ping cho .111
  Lessons/L06_UdpTcp/    bài 06: UDP echo (5000), TCP echo (5001) bằng lwIP raw API
  Lessons/L07_Dhcp/      bài 07: DHCP, lease, IP tĩnh, xử lý rút/cắm cáp
  Lessons/L08_EthDrv/    bài 08: Eth driver tự viết (Bsw/Mcal/Eth), tạm dừng lwIP
  Lessons/L09_EthTrcv/   bài 09: EthTrcv cho LAN8720A (Bsw/Ecual/EthTrcv)
  Lessons/L10_EthIf/     bài 10: EthIf + TcpIp (lwIP chạy trên Eth/EthIf tự viết)
  Lessons/L11_EthSmComM/ bài 11: EthSM và ComM
  Lessons/L12_SoAdPduR/  bài 12: SoAd và PduR
  Lessons/L13_Vlan/      bài 13: VLAN 802.1Q, chèn tag bằng phần mềm, loopback MAC
  Lessons/L14_SomeIp/    bài 14: SOME/IP server + SOME/IP-SD
  Lessons/L15_Doip/      bài 15: DoIP entity (UDP/TCP 13400)
  Lessons/L16_NmTsyn/    bài 16: UdpNm thu nhỏ + đồng hồ PTP phần cứng
  Lessons/L17_EthSwt/    bài 17 (phần B, học sau bài 12): EthSwt, switch mềm 4 cổng + 2 ECU ảo
Bsw/                     module AUTOSAR tự viết (Phần B), xem Bsw/README.md
docs/index.html          lý thuyết từng bài, mở bằng trình duyệt
tools/                   script Python (chỉ thư viện chuẩn) chạy trên PC cho bài 4, 6, 8–12, 14–16
```

## Thêm một bài mới (ví dụ bài 2)
1. Tạo `App/Lessons/L02_Autoneg/l02_autoneg.c/.h`, viết `L02_Init()` và `L02_MainFunction()`.
2. Thêm một dòng vào bảng `LESSONS[]` trong `App/app_main.c`, sau đó đặt `LESSON_ID 2`.
3. Tạo `docs/lesson02-*.html` và điền `file:` cho bài 2 trong `docs/index.html`.

Build bằng STM32CubeIDE: các thư mục `App` và `Bsw` đã có trong source folders và include paths của `.cproject`.

## Script phía PC
Chạy bằng Python 3 trên Windows, ví dụ `python tools/lesson06_udp_echo.py 192.168.0.110`.
Mỗi script có `-h`. Nếu không nhận được gói trả về, kiểm tra Windows Firewall cho phép Python nhận UDP.
