# Học Ethernet trong AUTOSAR · STM32F407VET6 + LAN8720A

```
Core/ LWIP/ Drivers/ Middlewares/   CubeMX sinh ra: chỉ sửa trong /* USER CODE */
App/
  lesson_select.h        #define LESSON_ID  -> chọn bài chạy trên mạch
  app_main.c/.h          App_Init / App_MainFunction (main.c chỉ gọi 2 hàm này)
  Common/eth_diag.c/.h   biến dbg_* để xem trong Live Expressions
  Lessons/lesson.h       interface chung của mỗi bài
  Lessons/L01_Mdio/      bài 01: tự viết Mii_Read / Mii_Write
Bsw/                     module AUTOSAR tự viết (Phần B), xem Bsw/README.md
docs/index.html          lý thuyết từng bài, mở bằng trình duyệt
```

## Thêm một bài mới (ví dụ bài 2)
1. Tạo `App/Lessons/L02_Autoneg/l02_autoneg.c/.h`, viết `L02_Init()` và `L02_MainFunction()`.
2. Thêm một dòng vào bảng `LESSONS[]` trong `App/app_main.c`, sau đó đặt `LESSON_ID 2`.
3. Tạo `docs/lesson02-*.html` và điền `file:` cho bài 2 trong `docs/index.html`.

Build bằng STM32CubeIDE: các thư mục `App` và `Bsw` đã có trong source folders và include paths của `.cproject`.
