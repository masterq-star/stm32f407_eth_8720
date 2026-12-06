/*
 * EthSwt.h - Ethernet Switch Driver (ECU Abstraction) - switch MEM 4 cong. Bai 17: docs/lesson17-ethswt.html
 *
 * TRUNG THUC: mach khong co switch IC. Trong ECU that, EthSwt la driver cho mot chip switch (cau hinh
 * qua SPI/MDIO), chip tu chuyen frame bang phan cung va CPU chi thay luu luong cua host port.
 * O day "chip" duoc viet bang C (EthSwt.c) va chay trong vong lap chinh, nen:
 *   - Cong vat ly P1 chinh la Eth controller + LAN8720A; host port P0 la duong noi bo toi EthIf.
 *   - Moi frame (ke ca frame giua 2 cong noi bo) di qua CPU.
 * API mang ten theo SWS EthSwt (R4.x) de hoc cach dung; chu ky co the khac chut it giua cac ban SWS.
 *
 * Luong frame:
 *   Day -> Eth_Receive -> EthIf_RxIndication -> [hook UplinkRx] EthSwt: hoc MAC nguon, tra ARL,
 *        -> cong ra: P0 (them tail tag -> EthIf_Lsn_HostRxIndication -> EthSwt_EthRxProcessFrame
 *           bo tag, ghi cong vao -> TcpIp), P2/P3 (endpoint cua bai hoc)
 *   lwIP -> TcpIp -> EthIf_ProvideTxBuffer (+ EthSwt_EthTxAdaptBufferLength) -> EthIf_Transmit
 *        -> EthSwt_EthTxProcessFrame (them tail tag theo EthSwt_SetMgmtInfo) -> [hook HostTx] EthSwt:
 *           bo tag, tra ARL -> P1 (EthIf goi Eth_Transmit) va/hoac P2/P3 (chep)
 *   ECU ao -> EthSwt_Lsn_PortTransmit -> EthSwt -> P1 (Eth_Stm32_TransmitSrc), P0, cong ao kia
 *
 * LECH SWS / DON GIAN HOA (co chu y):
 *   - 1 switch, toi da 8 cong, khong co Spi/MDIO toi chip (khong co chip).
 *   - Dia chi MAC dich cua frame nhan tu Eth doc o PhysAddrPtr - 6: Eth.c cua du an giao con tro vao
 *     buffer frame lien tuc (dich | nguon | EtherType | payload). Khong dung duoc voi driver khac.
 *   - VLAN: chi loc thanh vien (ingress + egress) theo VID, khong them/bot tag.
 *   - EthSwt_StoreConfiguration chi luu trong RAM (khong co NvM).
 *   - Mirroring: cau truc rut gon (EthSwt_Cfg.h).
 *   - Cac ham EthSwt_Lsn_* la rieng cho bai hoc (endpoint cong ao, quan sat, so sanh voi bai tap).
 *
 * Phu thuoc: EthSwt.h -> EthSwt_Cfg.h, EthIf.h (kieu hook) ; EthSwt.c -> Eth.h, EthTrcv.h, EthIf.h
 */
#ifndef ETHSWT_H
#define ETHSWT_H

#include "Eth_GeneralTypes.h"
#include "EthSwt_Cfg.h"
#include "EthIf.h"

/* ================= API chuan (ten theo SWS EthSwt) ================= */
void           EthSwt_Init(const EthSwt_ConfigType *CfgPtr);

/* Bat / tat 1 cong. DOWN: cong khong nhan, khong gui; dong ARL dong cua cong bi xoa. */
Std_ReturnType EthSwt_SetSwitchPortMode(uint8 SwitchIdx, uint8 SwitchPortIdx, Eth_ModeType PortMode);
Std_ReturnType EthSwt_GetSwitchPortMode(uint8 SwitchIdx, uint8 SwitchPortIdx, Eth_ModeType *PortModePtr);

/* P1: hoi EthTrcv cua cong. P0: ACTIVE neu cong bat. Cong ao: ACTIVE neu bat va da gan endpoint. */
Std_ReturnType EthSwt_GetLinkState(uint8 SwitchIdx, uint8 SwitchPortIdx, EthTrcv_LinkStateType *LinkStatePtr);
Std_ReturnType EthSwt_GetBaudRate(uint8 SwitchIdx, uint8 SwitchPortIdx, EthTrcv_BaudRateType *BaudRatePtr);
Std_ReturnType EthSwt_GetDuplexMode(uint8 SwitchIdx, uint8 SwitchPortIdx, EthTrcv_DuplexModeType *DuplexModePtr);

/* MAC nay dang o cong nao (tra ARL, moi VLAN). E_NOT_OK neu chua hoc. */
Std_ReturnType EthSwt_GetPortMacAddr(const uint8 *MacAddrPtr, uint8 *SwitchIdxPtr, uint8 *PortIdxPtr);
/* *LenPtr vao: so phan tu cua mang; ra: so dong da chep. */
Std_ReturnType EthSwt_GetArlTable(uint8 SwitchIdx, uint32 *LenPtr, EthSwt_MacVlanType *ArlTableListPtr);

Std_ReturnType EthSwt_SetMacLearningMode(uint8 SwitchIdx, uint8 SwitchPortIdx, EthSwt_MacLearningType MacLearningMode);
/* Them / bot cong khoi VLAN VlanId (1..4094) */
Std_ReturnType EthSwt_EnableVlan(uint8 SwitchIdx, uint8 SwitchPortIdx, uint16 VlanId, boolean Enable);

/* Luu bang MAC da hoc (thanh dong tinh) / xoa cau hinh da luu. Switch mem: chi trong RAM. */
Std_ReturnType EthSwt_StoreConfiguration(uint8 SwitchIdx);
Std_ReturnType EthSwt_ResetConfiguration(uint8 SwitchIdx);

/* Port mirroring */
Std_ReturnType EthSwt_WritePortMirrorConfiguration(uint8 MirroredSwitchIdx,
                                                   const EthSwt_PortMirrorCfgType *PortMirrorConfigurationPtr);
Std_ReturnType EthSwt_ReadPortMirrorConfiguration(uint8 MirroredSwitchIdx,
                                                  EthSwt_PortMirrorCfgType *PortMirrorConfigurationPtr);
Std_ReturnType EthSwt_DeletePortMirrorConfiguration(uint8 MirroredSwitchIdx);
Std_ReturnType EthSwt_SetPortMirrorState(uint8 MirroredSwitchIdx, EthSwt_PortMirrorStateType PortMirrorState);
Std_ReturnType EthSwt_GetPortMirrorState(uint8 MirroredSwitchIdx, EthSwt_PortMirrorStateType *PortMirrorStatePtr);

/* Quan ly frame (management frame). EthIf goi cac ham nay (o day qua EthIf_Lsn_SwitchHooksType).
 * SWS khai bao DataPtr la uint8** khong const o phia Rx; o day dung const vi buffer chi doc. */
Std_ReturnType EthSwt_SetMgmtInfo(uint8 CtrlIdx, Eth_BufIdxType BufIdx, const EthSwt_MgmtInfoType *MgmtInfoPtr);
Std_ReturnType EthSwt_EthRxProcessFrame(uint8 CtrlIdx, Eth_BufIdxType BufIdx, const uint8 **DataPtr,
                                        uint16 *LengthPtr, boolean *IsMgmtFrameOnlyPtr);
Std_ReturnType EthSwt_EthRxFinishedIndication(uint8 CtrlIdx, Eth_BufIdxType BufIdx);
Std_ReturnType EthSwt_EthTxAdaptBufferLength(uint16 *LengthPtr);
Std_ReturnType EthSwt_EthTxProcessFrame(uint8 CtrlIdx, Eth_BufIdxType BufIdx, uint8 **DataPtr, uint16 *LengthPtr);
Std_ReturnType EthSwt_EthTxFinishedIndication(uint8 CtrlIdx, Eth_BufIdxType BufIdx);

/* Chu ky (moi vong lap): giao frame trong hang doi noi bo; moi 1 s: lao hoa ARL */
void           EthSwt_MainFunction(void);

/* ================= Rieng cho bai hoc (KHONG co trong SWS) ================= */

/* Bang hook cho EthIf_Lsn_SetSwitchHooks (thay cau hinh EthIfSwitch) */
const EthIf_Lsn_SwitchHooksType *EthSwt_Lsn_GetEthIfHooks(void);

/* Endpoint cong ao: switch goi RxFn(cong, frame day du tu MAC dich, do dai khong CRC).
 * Frame chi hop le trong luc goi. Endpoint gui bang EthSwt_Lsn_PortTransmit. */
typedef void (*EthSwt_Lsn_PortRxFnType)(uint8 PortIdx, const uint8 *FramePtr, uint16 FrameLen);
Std_ReturnType EthSwt_Lsn_AttachPort(uint8 PortIdx, EthSwt_Lsn_PortRxFnType RxFn);
Std_ReturnType EthSwt_Lsn_PortTransmit(uint8 PortIdx, const uint8 *FramePtr, uint16 FrameLen);

/* Quyet dinh chuyen frame (ham tham chieu, khong doi trang thai): mat na cong ra, chua tinh mirror.
 * Bai tap 17.6 viet lai ham nay. */
uint8          EthSwt_Lsn_ForwardMask(uint8 InPort, const uint8 *DstMac, uint16 Vid);
/* Tra ARL theo (MAC, VID). TRUE + *PortPtr neu co. */
boolean        EthSwt_Lsn_ArlLookup(const uint8 *MacAddrPtr, uint16 Vid, uint8 *PortPtr);
/* TRUE neu cong dang ACTIVE va la thanh vien VLAN Vid */
boolean        EthSwt_Lsn_PortCanForward(uint8 PortIdx, uint16 Vid);

Std_ReturnType EthSwt_Lsn_AddStaticEntry(const uint8 *MacAddrPtr, uint16 Vid, uint8 PortIdx);
void           EthSwt_Lsn_ClearArl(boolean IncludeStatic);
void           EthSwt_Lsn_SetAgingTime(uint16 Seconds);

/* Hook xem moi quyet dinh chuyen (sau hoc MAC, truoc mirror). Khong goi cho frame co dieu huong. */
typedef void (*EthSwt_Lsn_FrameHookType)(uint8 InPort, const uint8 *DstMac, const uint8 *SrcMac,
                                         uint16 Vid, uint8 EgressMask);
void           EthSwt_Lsn_SetFrameHook(EthSwt_Lsn_FrameHookType Hook);

/* Xem 1 dong ARL (de hien Live Expressions). FALSE neu dong trong. */
typedef struct
{
  EthSwt_MacVlanType entry;
  uint8   isStatic;
  uint32  ageS;          /* giay tu lan cuoi thay MAC nay lam MAC nguon */
} EthSwt_Lsn_ArlViewType;
boolean        EthSwt_Lsn_GetArlEntry(uint8 Index, EthSwt_Lsn_ArlViewType *ViewPtr);

typedef struct
{
  uint32 rxFrames;       /* frame vao cong duoc nhan */
  uint32 rxBytes;        /* byte (tu MAC dich, khong CRC) */
  uint32 rxBcMc;         /* trong do: broadcast/multicast */
  uint32 rxDropped;      /* vao cong nhung bi bo (cong DOWN, khong la thanh vien VLAN) */
  uint32 txFrames;       /* frame giao ra cong */
  uint32 txDropped;      /* muon giao nhung that bai (het buffer Eth, hang doi day, chua gan endpoint) */
  uint32 txMirror;       /* trong txFrames: ban sao mirror */
} EthSwt_Lsn_PortCountersType;

typedef struct
{
  EthSwt_Lsn_PortCountersType port[ETHSWT_NUM_PORTS];
  uint8  portMode[ETHSWT_NUM_PORTS];      /* 0 DOWN, 1 ACTIVE */
  uint8  learning[ETHSWT_NUM_PORTS];      /* EthSwt_MacLearningType */
  uint32 learned;          /* dong ARL moi */
  uint32 moved;            /* MAC doi cong (station move) */
  uint32 agedOut;          /* dong bi lao hoa xoa */
  uint32 arlFull;          /* muon hoc nhung bang day */
  uint32 arlUsed;          /* so dong dang dung */
  uint32 knownUnicast;     /* frame unicast tim thay trong ARL -> 1 cong */
  uint32 unknownUnicast;   /* unicast khong co trong ARL -> flood */
  uint32 bcMcFlood;        /* broadcast/multicast -> flood */
  uint32 filteredSamePort; /* dich nam ngay cong vao -> bo (khong gui nguoc) */
  uint32 hostFiltered;     /* flood toi host nhung MAC dich khong phai host -> bo (bo loc MAC host) */
  uint32 steered;          /* frame host co tail tag dieu huong cong ra */
  uint32 mirrored;         /* ban sao mirror da tao */
  uint32 queued, queueFull, queueHighWater;
  uint32 rxTagErr;         /* tail tag khong hop le */
  uint32 detErrors;
  EthSwt_MgmtInfoType lastRxMgmtInfo;     /* cong vao cua frame cuoi cung host nhan */
  uint8  lastRxTailTag, lastTxTailTag;
  uint32 hostRxFromPort[ETHSWT_NUM_PORTS]; /* frame host nhan, theo cong vao (tu tail tag) */
  uint16 agingTimeS;
  uint8  mirrorEnabled;
} EthSwt_Lsn_DiagType;

const EthSwt_Lsn_DiagType *EthSwt_Lsn_GetDiag(void);
void EthSwt_Lsn_ResetCounters(void);

#endif /* ETHSWT_H */
