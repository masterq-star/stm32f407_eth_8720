# Bsw — các module AUTOSAR tự viết (Phần B, bài 8–12 và 17)

Code ở đây **được giữ lại và mở rộng dần**, khác với `App/Lessons/` là các bài thực hành có thể bỏ đi.
Các module bám theo **AUTOSAR R4.4** (rút gọn), chạy polling, không RTOS.

| Thư mục            | Module                                   | Bài   | Trạng thái | Thay thế cho                      |
|--------------------|------------------------------------------|-------|------------|-----------------------------------|
| `General/`         | `Std_Types.h`, `ComStack_Types.h`, `Eth_GeneralTypes.h`, `TcpIp_GeneralTypes.h`, `BswStack.c/.h` | 8–12 | có | – |
| `Mcal/Eth/`        | Eth Driver: `Eth.c/.h`, `Eth_Cfg.c/.h`   | 8     | đầy đủ     | `HAL_ETH_*`, `Mii_Read` của bài 1  |
| `Ecual/EthTrcv/`   | EthTrcv cho LAN8720A: `EthTrcv.c/.h`, `EthTrcv_Cfg.c/.h` | 9 | đầy đủ | `Drivers/BSP/Components/lan8742` |
| `Ecual/EthIf/`     | EthIf: `EthIf.c/.h`, `EthIf_Cbk.h`, `EthIf_Cfg.c/.h` | 10 | đầy đủ | `LWIP/Target/ethernetif.c` |
| `Ecual/EthSwt/`    | EthSwt (switch **mềm** 4 cổng, mạch không có switch IC): `EthSwt.c/.h`, `EthSwt_Cfg.c/.h` | 17 | có | – |
| `Services/TcpIp/`  | TcpIp (lớp bọc lwIP để học): `TcpIp.c/.h`, `TcpIp_Cbk.h` | 10–12 | có | `ethernetif_input`, `MX_LWIP_Process` |
| `Services/EthSM/`  | EthSM: `EthSM.c/.h`, `EthSM_Cbk.h`       | 11    | có         | link callback trong `LWIP/App/lwip.c` |
| `Services/ComM/`   | ComM: `ComM.c/.h`, `ComM_Types.h`, `ComM_BusSm.h` | 11 | có (1 kênh, 2 user) | – |
| `Services/SoAd/`   | SoAd: `SoAd.c/.h`, `SoAd_Cbk.h`, `SoAd_Cfg.c/.h` | 12 | có (IF, UDP + TCP server) | socket lwIP trực tiếp (bài 6) |
| `Services/PduR/`   | PduR: `PduR.c/.h`, `PduR_Cfg.c`, `PduR_SoAd.h`, `PduR_Com.h` | 12 | có (IF, tĩnh) | – |

Chưa có: Com, Nm, BswM, EcuM, Det, Dem, TP API của SoAd (DoIP cần). Bài học đóng vai Com/BswM qua hook.

## Phụ thuộc include

```
Std_Types.h  <-  ComStack_Types.h  <-  Eth_GeneralTypes.h
                 ComStack_Types.h  <-  TcpIp_GeneralTypes.h
Eth.h       -> Std_Types, ComStack_Types, Eth_GeneralTypes, Eth_Cfg.h
Eth.c       -> Eth.h, EthIf_Cbk.h, stm32f4xx_hal.h (chỉ thanh ghi CMSIS + HAL_GetTick + HAL_RCC_GetHCLKFreq)
EthTrcv.h   -> Eth_GeneralTypes, EthTrcv_Cfg.h
EthTrcv.c   -> EthTrcv.h, EthIf.h, stm32f4xx_hal.h (HAL_GetTick)
EthIf.h     -> Eth_GeneralTypes, EthIf_Cbk.h, EthIf_Cfg.h
EthIf.c     -> EthIf.h, Eth.h, EthTrcv.h, EthSM_Cbk.h
EthIf_Cfg.c -> EthIf.h, TcpIp_Cbk.h, Eth_Cfg.h, EthTrcv_Cfg.h
EthSwt.h    -> Eth_GeneralTypes, EthSwt_Cfg.h, EthIf.h (kiểu hook)
EthSwt.c    -> EthSwt.h, Eth.h, EthTrcv.h, EthIf.h, stm32f4xx_hal.h (HAL_GetTick)
EthSwt_Cfg.c-> EthSwt.h, Eth_Cfg.h, EthTrcv_Cfg.h
TcpIp.h     -> TcpIp_GeneralTypes, TcpIp_Cbk.h (-> Eth_GeneralTypes)
TcpIp.c     -> TcpIp.h, EthIf.h, EthSM_Cbk.h, SoAd_Cbk.h, lwip/*
EthSM.h     -> ComM_Types.h, EthSM_Cbk.h (-> Eth_GeneralTypes, TcpIp_GeneralTypes)
EthSM.c     -> EthSM.h, EthIf.h, TcpIp.h, ComM_BusSm.h
ComM.h      -> ComM_Types.h, ComM_BusSm.h ;  ComM.c -> ComM.h, EthSM.h
SoAd.h      -> ComStack_Types, TcpIp_GeneralTypes, SoAd_Cfg.h, SoAd_Cbk.h
SoAd.c      -> SoAd.h, TcpIp.h, PduR_SoAd.h
PduR.h      -> ComStack_Types, PduR_SoAd.h, PduR_Com.h ;  PduR.c -> PduR.h, SoAd.h ;  PduR_Cfg.c -> PduR.h, SoAd_Cfg.h
BswStack.c  -> mọi module trên
```

Vì EthIf gọi `TcpIp_RxIndication` (qua bảng owner) và `EthSM_TrcvLinkStateChg`, mọi bài dùng EthIf (kể cả bài 8–9)
phải link cùng `TcpIp.c`, `EthSM.c`, `ComM.c`, `SoAd.c`, `SoAd_Cfg.c`, `PduR.c`, `PduR_Cfg.c`. Bài 8–9 không gọi
`EthIf_Init`, nên EthIf chỉ chuyển frame cho hook và không gọi các module đó lúc chạy.

## BswStack (bài 10–12)

`BswStack_Init(level)`: `BSWSTACK_LEVEL_TCPIP` (1) = Eth, EthTrcv, EthIf, TcpIp; `BSWSTACK_LEVEL_ETHSM` (2) = thêm EthSM, ComM;
`BSWSTACK_LEVEL_SOAD` (3) = thêm SoAd, PduR. Trước đó bài học phải gọi `App_SetNetworkStackRunning(false)` và `HAL_ETH_Stop(&heth)`.
`BswStack_MainFunction()` gọi trong vòng lặp chính:
- mỗi lần: `EthIf_MainFunctionRx`, `EthIf_MainFunctionTx`
- mỗi 10 ms: `TcpIp_MainFunction` (gồm `sys_check_timeouts`), `EthSM_MainFunction`, `ComM_MainFunction_0`, `SoAd_MainFunction`, `Eth_MainFunction`
- mỗi 100 ms: `EthIf_MainFunctionState`, `EthTrcv_MainFunction`

## Eth (bài 8) — API

Chuẩn (SWS R4.4): `Eth_Init(const Eth_ConfigType*)`, `Eth_SetControllerMode`, `Eth_GetControllerMode`,
`Eth_GetPhysAddr`, `Eth_SetPhysAddr`, `Eth_UpdatePhysAddrFilter` (chỉ broadcast/multicast),
`Eth_WriteMii`, `Eth_ReadMii`, `Eth_ProvideTxBuffer`, `Eth_Transmit`, `Eth_Receive`,
`Eth_TxConfirmation`, `Eth_MainFunction`, `Eth_GetVersionInfo`.

Riêng (không có trong SWS, tiền tố `Eth_Stm32_`): `Eth_Stm32_SetSpeedDuplex` (MACCR.FES/DM theo PHY),
`Eth_Stm32_GetStats`, `Eth_Stm32_GetRxDescRing`, `Eth_Stm32_GetTxDescRing`, `Eth_Stm32_TransmitSrc` (bài 17: chọn MAC nguồn).

Điểm cần nhớ:
- Viết thẳng trên thanh ghi, không dùng `HAL_ETH_*`. Descriptor thường 4 word (EDE = 0), chain mode,
  8 Rx + 4 Tx buffer 1536 byte trong SRAM. GPIO/clock/RMII do `HAL_ETH_MspInit`/`HAL_ETH_Init` làm lúc khởi động.
- `Eth_Init` reset DMA (`DMABMR.SR`, timeout 500 ms; cần REF_CLK) → mode DOWN. `Eth_SetControllerMode(ACTIVE)` dựng lại vòng descriptor.
- `Eth_ProvideTxBuffer` trả con trỏ tới **payload** (sau 14 byte header); tối đa 1504 byte (1500 + VLAN tag).
  `Eth_Transmit` tự điền MAC đích/nguồn/EtherType. `LenByte = 0` = trả buffer không gửi.
- Tx luôn bật chèn checksum phần cứng (CIC = 11) vì lwIP có `CHECKSUM_GEN_* = 0`: để trường checksum = 0.
- Rx: `EthIf_RxIndication(Ctrl, FrameType, IsBroadcast, SrcMac, DataPtr, LenByte)`; con trỏ chỉ hợp lệ trong callback.
  LenByte không gồm CRC nhưng **có gồm padding**. `ETH_RX_CHECKSUM_OFFLOAD` mặc định STD_OFF (lwIP có `CHECKSUM_CHECK_* = 0`).
- `EthIf_TxConfirmation(Ctrl, BufIdx, Result)` (chữ ký R4.4) chỉ được gọi nếu `Eth_Transmit(..., TxConfirmation = TRUE, ...)`.
- Bộ lọc mặc định: unicast MAC 00:80:E1:00:00:00 + broadcast + mọi multicast (PAM).

## EthTrcv (bài 9) — API

`EthTrcv_Init`, `EthTrcv_SetTransceiverMode`, `EthTrcv_GetTransceiverMode`, `EthTrcv_StartAutoNegotiation`,
`EthTrcv_GetLinkState`, `EthTrcv_GetBaudRate`, `EthTrcv_GetDuplexMode`, `EthTrcv_MainFunction`, `EthTrcv_GetVersionInfo`;
riêng: `EthTrcv_Lan8720_GetDiag`.
- PHY ở MII 1 (cấu hình tĩnh), kiểm tra ID 0x0007/0xC0Fx. Không reset PHY khi init (tùy chọn `ETHTRCV_RESET_ON_INIT`).
- Truy cập PHY qua `EthIf_ReadMii/EthIf_WriteMii` → `Eth_ReadMii/Eth_WriteMii`. Phải gọi `Eth_Init` trước `EthTrcv_Init`.
- DOWN = BCR.PDN (xóa ANEN trước). Thứ tự: controller DOWN trước PHY; PHY ACTIVE trước controller.
- EthTrcv không tự báo link đổi: tầng trên hỏi `EthTrcv_GetLinkState` định kỳ, khi ACTIVE thì hỏi baud/duplex rồi gọi `Eth_Stm32_SetSpeedDuplex`.

## EthIf (bài 10) — API

Chuẩn: `EthIf_Init`, `EthIf_SetControllerMode` (lên: EthTrcv rồi Eth; xuống: Eth rồi EthTrcv; đồng bộ), `EthIf_GetControllerMode`,
`EthIf_GetPhysAddr`, `EthIf_GetVlanId`, `EthIf_ProvideTxBuffer` (nhớ owner theo FrameType), `EthIf_Transmit`,
`EthIf_ReadMii`/`EthIf_WriteMii` (chữ ký giống `Eth_ReadMii`), `EthIf_RxIndication`/`EthIf_TxConfirmation` (`EthIf_Cbk.h`),
`EthIf_MainFunctionRx` (tối đa `RxFramesPerCall` = 8 frame), `EthIf_MainFunctionTx`, `EthIf_MainFunctionState` (hỏi link,
`Eth_Stm32_SetSpeedDuplex`, rồi `EthSM_TrcvLinkStateChg`).
Riêng: `EthIf_SetTestHooks` (bài 8–9, gọi trước khi phân phối), `EthIf_SetLinkHook` (bài 10), `EthIf_Lsn_RegisterFrameOwner`,
`EthIf_Lsn_UnregisterFrameOwner`, `EthIf_Lsn_FindOwner`, `EthIf_Lsn_GetStats`, `EthIf_Lsn_ResetStats`.
- 1 controller EthIf (Eth 0, Trcv 0, không VLAN, MTU 1500). Có đường VLAN tag/untag cho bài 13.
- Owner tĩnh: 0x0800, 0x0806 → `TcpIp_RxIndication`; thêm 2 owner động lúc chạy.

Bài 17 thêm vào EthIf (riêng, không có trong SWS): `EthIf_Lsn_SetSwitchHooks(const EthIf_Lsn_SwitchHooksType *)`
(thay cấu hình tĩnh EthIfSwitch; `EthIf_Init` đặt lại NULL) và `EthIf_Lsn_HostRxIndication(...)` (switch giao frame ra host port).
Khi có hook: `EthIf_RxIndication` → `UplinkRx` (switch giữ frame); host port → `RxProcessFrame` (= `EthSwt_EthRxProcessFrame`,
bỏ tail tag) → phân phối như cũ → `RxFinishedIndication`; `EthIf_ProvideTxBuffer` gọi `TxAdaptBufferLength`; `EthIf_Transmit` gọi
`TxProcessFrame` → `HostTx` (switch quyết định có ra Eth hay chỉ tới cổng nội bộ) → `TxFinishedIndication`. Không có hook: y như bài 10.
Thống kê mới ở cuối `EthIf_Lsn_StatsType`: `swUplinkRx`, `swHostRx`, `swRxTagErr`, `swTxInternal`.

## EthSwt (bài 17) — switch mềm

Mạch **không có switch IC**. EthSwt là switch 4 cổng chạy trong MCU, API mang tên SWS EthSwt (R4.x, chữ ký có thể khác giữa các bản):
`EthSwt_Init`, `EthSwt_SetSwitchPortMode`/`GetSwitchPortMode`, `EthSwt_GetLinkState`/`GetBaudRate`/`GetDuplexMode` (P1 hỏi EthTrcv),
`EthSwt_GetPortMacAddr`, `EthSwt_GetArlTable`, `EthSwt_SetMacLearningMode`, `EthSwt_EnableVlan`, `EthSwt_StoreConfiguration`/`ResetConfiguration`
(chỉ RAM), `EthSwt_WritePortMirrorConfiguration`/`Read...`/`Delete...`, `EthSwt_SetPortMirrorState`/`GetPortMirrorState`,
`EthSwt_SetMgmtInfo`, `EthSwt_EthRxProcessFrame`, `EthSwt_EthRxFinishedIndication`, `EthSwt_EthTxAdaptBufferLength`, `EthSwt_EthTxProcessFrame`,
`EthSwt_EthTxFinishedIndication`, `EthSwt_MainFunction` (bài học tự gọi mỗi vòng lặp; BswStack không gọi).
Riêng: `EthSwt_Lsn_GetEthIfHooks`, `EthSwt_Lsn_AttachPort`/`PortTransmit` (endpoint cổng ảo), `EthSwt_Lsn_ForwardMask` (quyết định chuyển,
thuần), `EthSwt_Lsn_ArlLookup`, `EthSwt_Lsn_PortCanForward`, `EthSwt_Lsn_AddStaticEntry`, `EthSwt_Lsn_ClearArl`, `EthSwt_Lsn_SetAgingTime`,
`EthSwt_Lsn_SetFrameHook`, `EthSwt_Lsn_GetArlEntry`, `EthSwt_Lsn_GetDiag`, `EthSwt_Lsn_ResetCounters`.
- Cổng: P0 Host (EthIf/TcpIp), P1 Uplink (Eth 0 + EthTrcv 0), P2/P3 cổng ảo (bài 17 gắn 2 "ECU ảo"). Cổng khởi tạo DOWN.
- ARL 32 dòng (MAC + VID → cổng), học MAC nguồn, lão hóa (mặc định 300 s), dòng tĩnh cho MAC host; flood broadcast/multicast/unicast lạ;
  lọc khi đích ở ngay cổng vào. VLAN: chỉ lọc thành viên theo VID, không thêm/bớt tag. Mirror: ingress/egress mask → capture port.
- Tail tag 1 byte giữa switch và host: Rx = số cổng vào, Tx = mặt nạ cổng ra (0 = tra ARL).
- `EthSwt_Init` mở bộ lọc MAC của Eth (`Eth_UpdatePhysAddrFilter(broadcast)` = promiscuous) để nhận frame cho MAC của ECU ảo.
- Đọc MAC đích của frame nhận ở `PhysAddrPtr - 6` (Eth.c giao buffer liên tục): chỉ đúng với Eth driver của dự án.
- Hàng đợi nội bộ 4 frame: không gọi ngược vào lwIP khi đang ở trong lwIP.

Eth (bài 17) thêm `Eth_Stm32_TransmitSrc(...)`: như `Eth_Transmit` nhưng chọn MAC nguồn (cho frame của ECU ảo ra cổng P1).

## TcpIp (bài 10–12) — lớp bọc lwIP, không phải TcpIp AUTOSAR

`TcpIp_Init`, `TcpIp_RequestComMode(Ctrl, ONLINE/ONHOLD/OFFLINE)` (link up/down, DHCP start / release), `TcpIp_MainFunction`,
`TcpIp_RxIndication` (chép frame vào pbuf, `gnetif.input`), socket kiểu SWS: `TcpIp_SoAdGetSocket`, `TcpIp_Bind`, `TcpIp_TcpListen`,
`TcpIp_Close` (TCP đóng trễ trong MainFunction), `TcpIp_UdpTransmit`, `TcpIp_TcpTransmit` (DataPtr không được NULL),
`TcpIp_TcpReceived`, `TcpIp_GetIpAddr`; riêng: `TcpIp_Lsn_GetDiag`.
- `gnetif.linkoutput` được đổi sang `TcpIp_LinkOutput` (pbuf → `EthIf_ProvideTxBuffer`/`EthIf_Transmit`). BUSY thì thử lại 1 lần.
- Báo lên: `EthSM_TcpIpModeIndication`, `SoAd_LocalIpAddrAssignmentChg`, `SoAd_RxIndication`, `SoAd_TcpAccepted`, `SoAd_TcpIpEvent`, `SoAd_TxConfirmation`.

## EthSM, ComM (bài 11)

EthSM: `EthSM_Init`, `EthSM_RequestComMode`, `EthSM_GetCurrentComMode`, `EthSM_GetCurrentInternalMode`, `EthSM_MainFunction`;
callback `EthSM_TrcvLinkStateChg(CtrlIdx, State)`, `EthSM_TcpIpModeIndication(CtrlIdx, State)`; riêng: `EthSM_Lsn_NextState`
(bảng chuyển trạng thái thuần), `EthSM_Lsn_GetDiag`. Trạng thái OFFLINE, WAIT_TRCVLINK, WAIT_ONLINE, ONLINE, ONHOLD, WAIT_OFFLINE;
sự kiện theo mức, tối đa 3 phép chuyển mỗi lần gọi.
ComM: `ComM_Init`, `ComM_RequestComMode`, `ComM_GetRequestedComMode`, `ComM_GetCurrentComMode`, `ComM_GetState`, `ComM_MainFunction_0`;
callback `ComM_BusSM_ModeIndication(Channel, ComM_ModeType *)`; riêng: `ComM_Lsn_GetDiag`. 1 kênh, user Diag (0) và App (1),
READY_SLEEP `COMM_NM_LIGHT_TIMEOUT_MS` = 3000 ms.

## SoAd, PduR (bài 12)

SoAd: `SoAd_Init`, `SoAd_OpenSoCon`, `SoAd_CloseSoCon`, `SoAd_GetSoConMode`, `SoAd_GetRemoteAddr`, `SoAd_IfTransmit`, `SoAd_MainFunction`;
callback từ TcpIp trong `SoAd_Cbk.h`; riêng: `SoAd_SetSoConModeChgHook`, `SoAd_Lsn_DecodeHeader`, `SoAd_Lsn_GetDiag`.
- SoCon 0: UDP 50012, remote wildcard, alive timeout 30 s. SoCon 1: TCP server 50013, 1 client. Cả hai có PDU header
  (4 byte ID + 4 byte độ dài, big endian), PDU tối đa 256 byte, bộ đệm gom TCP 512 byte.
- TxConfirmation: UDP ở MainFunction kế tiếp; TCP khi đủ byte được ACK (hàng đợi 4 PDU).

PduR: `PduR_Init`, `PduR_SoAdIfRxIndication`, `PduR_SoAdIfTxConfirmation`, `PduR_ComTransmit`; riêng: `PduR_SetComHooks`
(thay cho Com), `PduR_Lsn_GetDiag`. Định tuyến IF tĩnh, tối đa 2 đích mỗi đường, gateway trực tiếp không bộ đệm.

## Quy ước

- Tên file, tên hàm và kiểu dữ liệu theo đặc tả AUTOSAR (`Eth_ReadMii`, `Std_ReturnType`, ...). API ngoài chuẩn có tiền tố riêng (`Eth_Stm32_`, `EthTrcv_Lan8720_`, `<Module>_Lsn_`) hoặc là hook cho bài học (`EthIf_SetTestHooks`, `EthIf_SetLinkHook`, `SoAd_SetSoConModeChgHook`, `PduR_SetComHooks`).
- Mỗi module có `<Module>_Cfg.h` (+ `_Cfg.c`) chứa cấu hình (thay cho file sinh từ công cụ cấu hình).
- Module tầng trên chỉ gọi API của tầng ngay dưới: ComM → EthSM → EthIf/TcpIp, PduR → SoAd → TcpIp → EthIf → Eth / EthTrcv, không gọi thẳng HAL.
- Không có Det: lỗi tham số được đếm (`detErrors`).
- Khi lesson dùng Bsw: gọi `App_SetNetworkStackRunning(false)` và `HAL_ETH_Stop(&heth)` trước `Eth_Init` (hoặc `BswStack_Init`).
- Khi thêm thư mục con có header, thêm nó vào include paths trong `.cproject` (thư mục `Bsw` đã là source folder).
