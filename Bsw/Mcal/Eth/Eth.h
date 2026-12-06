/*
 * Eth.h - Eth Driver (MCAL) cho khoi ETH cua STM32F407, viet o muc thanh ghi.
 * Bai 8: docs/lesson08-eth-driver.html
 *
 * Phien ban dac ta theo: AUTOSAR R4.4 (SWS Ethernet Driver), polling, 1 controller, 1 FIFO.
 * Khac biet so voi SWS duoc danh dau "LECH SWS" trong Eth.c.
 *
 * Phu thuoc:
 *   Eth.h -> Std_Types.h, ComStack_Types.h, Eth_GeneralTypes.h, Eth_Cfg.h
 *   Eth.c -> them stm32f4xx_hal.h (chi dung thanh ghi CMSIS, HAL_GetTick, HAL_RCC_GetHCLKFreq)
 *            va EthIf_Cbk.h (goi len EthIf_RxIndication / EthIf_TxConfirmation)
 *
 * Mo hinh buffer:
 *   Rx: ETH_RX_BUF_TOTAL descriptor chain, moi descriptor 1 buffer ETH_RX_BUF_LEN_BYTE.
 *       Eth_Receive goi EthIf_RxIndication voi con tro vao buffer; con tro CHI HOP LE trong
 *       luc callback dang chay, sau do descriptor duoc tra lai cho DMA.
 *   Tx: ETH_TX_BUF_TOTAL buffer. Eth_ProvideTxBuffer cap BufIdx + con tro toi PHAN PAYLOAD
 *       (sau 14 byte header). Eth_Transmit tu dien header (MAC dich, MAC nguon, EtherType).
 */
#ifndef ETH_H
#define ETH_H

#include "Std_Types.h"
#include "ComStack_Types.h"
#include "Eth_GeneralTypes.h"
#include "Eth_Cfg.h"

/* ---------- Thong tin module ---------- */
#define ETH_VENDOR_ID               0x00FFU  /* tu dat: "tu viet", khong phai vendor ID dang ky */
#define ETH_MODULE_ID               88U      /* Eth Driver trong danh sach module AUTOSAR */
#define ETH_SW_MAJOR_VERSION        1U
#define ETH_SW_MINOR_VERSION        0U
#define ETH_SW_PATCH_VERSION        0U
#define ETH_AR_RELEASE_MAJOR_VERSION 4U
#define ETH_AR_RELEASE_MINOR_VERSION 4U
#define ETH_AR_RELEASE_REVISION_VERSION 0U

/* ================= API chuan (SWS Eth R4.4) ================= */

/* Khoi tao module: reset MAC/DMA, dat MDC, dia chi MAC, dung descriptor. Sau ham nay mode = DOWN */
void Eth_Init(const Eth_ConfigType *CfgPtr);

/* DOWN: dung DMA + MAC. ACTIVE: dung lai vong descriptor, bat MAC + DMA */
Std_ReturnType Eth_SetControllerMode(uint8 CtrlIdx, Eth_ModeType CtrlMode);
Std_ReturnType Eth_GetControllerMode(uint8 CtrlIdx, Eth_ModeType *CtrlModePtr);

/* Dia chi MAC cua controller (6 byte) */
void Eth_GetPhysAddr(uint8 CtrlIdx, uint8 *PhysAddrPtr);
void Eth_SetPhysAddr(uint8 CtrlIdx, const uint8 *PhysAddrPtr);

/* Bo loc dia chi: broadcast FF:FF:FF:FF:FF:FF = mo/dong promiscuous; multicast = bat/tat PAM.
 * Dia chi unicast khac: tra E_NOT_OK (chua ho tro). */
Std_ReturnType Eth_UpdatePhysAddrFilter(uint8 CtrlIdx, const uint8 *PhysAddrPtr, Eth_FilterActionType Action);

/* Doc / ghi thanh ghi PHY qua MDIO. TrcvIdx = dia chi PHY tren bus MDIO (0..31) */
Std_ReturnType Eth_WriteMii(uint8 CtrlIdx, uint8 TrcvIdx, uint8 RegIdx, uint16 RegVal);
Std_ReturnType Eth_ReadMii(uint8 CtrlIdx, uint8 TrcvIdx, uint8 RegIdx, uint16 *RegValPtr);

/* Xin buffer gui. *LenBytePtr vao: so byte payload can; ra: so byte duoc cap.
 * BUFREQ_E_BUSY: het buffer. BUFREQ_E_OVFL: xin qua lon (*LenBytePtr = kich thuoc lon nhat). */
BufReq_ReturnType Eth_ProvideTxBuffer(uint8 CtrlIdx, uint8 Priority, Eth_BufIdxType *BufIdxPtr,
                                      uint8 **BufPtr, uint16 *LenBytePtr);

/* Gui buffer da xin. LenByte = do dai payload (khong gom header). PhysAddrPtr = MAC dich.
 * TxConfirmation = TRUE: Eth_TxConfirmation se goi EthIf_TxConfirmation cho buffer nay.
 * LenByte = 0: tra buffer, khong gui. */
Std_ReturnType Eth_Transmit(uint8 CtrlIdx, Eth_BufIdxType BufIdx, Eth_FrameType FrameType,
                            boolean TxConfirmation, uint16 LenByte, const uint8 *PhysAddrPtr);

/* Lay toi da 1 frame tu vong Rx, goi EthIf_RxIndication, tra ve trang thai */
void Eth_Receive(uint8 CtrlIdx, uint8 FifoIdx, Eth_RxStatusType *RxStatusPtr);

/* Quet descriptor Tx da gui xong: giai phong buffer, goi EthIf_TxConfirmation neu duoc yeu cau */
void Eth_TxConfirmation(uint8 CtrlIdx);

/* Chay dinh ky: cap nhat bo dem loi, danh thuc DMA neu bi treo RBUS */
void Eth_MainFunction(void);

#if (ETH_VERSION_INFO_API == STD_ON)
void Eth_GetVersionInfo(Std_VersionInfoType *VersionInfoPtr);
#endif

/* ================= API rieng cua nha cung cap (KHONG co trong SWS) ================= */
/*
 * Dat toc do / duplex cua MAC (MACCR.FES, MACCR.DM) cho khop voi PHY.
 * SWS R4.x khong co API chuan cho viec nay. O day goi tu tang tren (bai 9: lesson; bai 10+: EthIf
 * khi nhan duoc link ACTIVE) sau khi hoi EthTrcv_GetBaudRate / EthTrcv_GetDuplexMode.
 * Neu MAC dang ACTIVE: tam tat TE/RE, doi, bat lai.
 */
Std_ReturnType Eth_Stm32_SetSpeedDuplex(uint8 CtrlIdx, EthTrcv_BaudRateType BaudRate,
                                        EthTrcv_DuplexModeType DuplexMode);

/*
 * Bai 17: nhu Eth_Transmit, nhung MAC nguon trong header = *SrcAddrPtr (NULL_PTR = MAC cua controller).
 * Switch mem (Bsw/Ecual/EthSwt) dung de gui frame cua cac "ECU ao" ra cong vat ly voi MAC cua chung.
 * SWS khong co API nay: trong ECU that, switch IC gui frame cua cong khac, CPU khong lam viec nay.
 */
Std_ReturnType Eth_Stm32_TransmitSrc(uint8 CtrlIdx, Eth_BufIdxType BufIdx, Eth_FrameType FrameType,
                                     boolean TxConfirmation, uint16 LenByte, const uint8 *PhysAddrPtr,
                                     const uint8 *SrcAddrPtr);

/* Bo dem thong ke cua driver (de quan sat trong bai hoc) */
typedef struct
{
  uint32 rxFrames;        /* frame nhan tot da giao cho EthIf */
  uint32 rxErrors;        /* frame loi (ES = 1) hoac khong vua 1 descriptor -> bo */
  uint32 rxMissed;        /* frame DMA bo vi het descriptor (cong don DMAMFBOCR.MFC) */
  uint32 rxOverflow;      /* frame bo vi tran FIFO (cong don DMAMFBOCR.MFA) */
  uint32 txFrames;        /* frame da trao cho DMA */
  uint32 txConfirmed;     /* frame DMA bao gui xong */
  uint32 txErrors;        /* frame DMA bao loi (TDES0.ES) */
  uint32 txBusy;          /* so lan Eth_ProvideTxBuffer tra BUFREQ_E_BUSY */
  uint32 rbusRecover;     /* so lan phai danh thuc DMA Rx (RBUS) */
  uint32 fatalBusError;   /* DMASR.FBES: DMA loi bus (vi du buffer o CCM) */
  uint32 resetTimeout;    /* Eth_Init: DMABMR.SR khong tu xoa (thieu REF_CLK?) */
  uint32 miiTimeout;      /* Eth_ReadMii/WriteMii het thoi gian */
  uint32 detErrors;       /* loi tham so / sai trang thai (thay cho Det) */
} Eth_Stm32_StatsType;

void Eth_Stm32_GetStats(uint8 CtrlIdx, Eth_Stm32_StatsType *StatsPtr);

/* Descriptor DMA dang thuong (4 word, chain mode). Chi doc, de bai hoc quan sat. */
typedef struct
{
  volatile uint32 Des0;   /* trang thai, OWN = bit 31 */
  volatile uint32 Des1;   /* do dai buffer, RCH/TCH ... */
  volatile uint32 Des2;   /* dia chi buffer 1 */
  volatile uint32 Des3;   /* dia chi descriptor ke tiep (chain) */
} Eth_Stm32_DescType;

const Eth_Stm32_DescType *Eth_Stm32_GetRxDescRing(uint8 CtrlIdx);
const Eth_Stm32_DescType *Eth_Stm32_GetTxDescRing(uint8 CtrlIdx);

/* Bit descriptor dang thuong (RM0090, muc Ethernet DMA descriptors), cong khai de bai hoc dung */
#define ETH_STM32_RDES0_OWN     0x80000000UL
#define ETH_STM32_RDES0_FL_MSK  0x3FFF0000UL
#define ETH_STM32_RDES0_FL_POS  16U
#define ETH_STM32_RDES0_ES      0x00008000UL
#define ETH_STM32_RDES0_FS      0x00000200UL
#define ETH_STM32_RDES0_LS      0x00000100UL
#define ETH_STM32_RDES1_RCH     0x00004000UL
#define ETH_STM32_RDES1_RBS1    0x00001FFFUL

#define ETH_STM32_TDES0_OWN     0x80000000UL
#define ETH_STM32_TDES0_IC      0x40000000UL
#define ETH_STM32_TDES0_LS      0x20000000UL
#define ETH_STM32_TDES0_FS      0x10000000UL
#define ETH_STM32_TDES0_CIC_FULL 0x00C00000UL  /* CIC = 11: chen checksum IP + TCP/UDP/ICMP (ca pseudo header) */
#define ETH_STM32_TDES0_TCH     0x00100000UL
#define ETH_STM32_TDES0_ES      0x00008000UL
#define ETH_STM32_TDES0_CTRL_MSK 0x7FF00000UL /* cac bit dieu khien CPU ghi, DMA khong sua */
#define ETH_STM32_TDES1_TBS1    0x00001FFFUL

#endif /* ETH_H */
