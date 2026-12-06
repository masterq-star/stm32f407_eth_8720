# Bsw — các module AUTOSAR tự viết (Phần B, bài 8–12)

Thư mục này đang trống. Code ở đây **được giữ lại và mở rộng dần**, khác với `App/Lessons/` là các bài thực hành có thể bỏ đi.

| Thư mục            | Module                            | Bài   | Thay thế cho                      |
|--------------------|-----------------------------------|-------|-----------------------------------|
| `Mcal/Eth/`        | Eth Driver: `Eth.c/.h`, `Eth_Cfg.h` | 8     | `HAL_ETH_*`, `Mii_Read` của bài 1  |
| `Ecual/EthTrcv/`   | EthTrcv cho LAN8720A              | 9     | `Drivers/BSP/Components/lan8742`  |
| `Ecual/EthIf/`     | EthIf                             | 10    | `LWIP/Target/ethernetif.c`        |
| `Services/`        | EthSM, ComM, TcpIp (bọc lwIP), SoAd | 11–12 | logic trong `LWIP/App/lwip.c`     |

Quy ước:
- Tên file, tên hàm và kiểu dữ liệu theo đặc tả AUTOSAR (`Eth_ReadMii`, `Std_ReturnType`, ...).
- Mỗi module có `<Module>_Cfg.h` chứa cấu hình (thay cho file sinh từ công cụ cấu hình).
- Module tầng trên chỉ gọi API của tầng ngay dưới: EthIf → Eth / EthTrcv, không gọi thẳng HAL.
- Khi thêm thư mục con có header, thêm nó vào include paths trong `.cproject`.
