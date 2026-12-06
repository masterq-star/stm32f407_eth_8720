/*
 * EthIf.h - Ethernet Interface (ECU Abstraction). Bai 10: docs/lesson10-ethif.html
 *
 * Theo AUTOSAR R4.4 SWS Ethernet Interface, rut gon, polling, khong ngat:
 *   - Controller abstraction: "EthIfCtrl" = 1 Eth controller + 1 EthTrcv (+ VLAN tuy chon).
 *     Tang tren (EthSM, TcpIp) chi biet chi so EthIfCtrl.
 *   - Phan phoi frame nhan theo EtherType toi owner duoc cau hinh (EthIfFrameOwnerConfig).
 *   - Ghi nho owner cua tung buffer gui de chuyen TxConfirmation ve dung module.
 *   - Theo doi link (EthIf_MainFunctionState): hoi EthTrcv_GetLinkState dinh ky; khi link len:
 *     EthTrcv_GetBaudRate/GetDuplexMode -> Eth_Stm32_SetSpeedDuplex -> EthSM_TrcvLinkStateChg.
 *
 * LECH SWS (co chu y):
 *   - EthIf_SetControllerMode dong bo: goi EthTrcv + Eth roi tra ve, khong co EthIf_CtrlModeIndication.
 *   - EthIf_ReadMii/WriteMii giu chu ky cua Eth_ReadMii (CtrlIdx = Eth controller, TrcvIdx = dia chi MII).
 *   - Cac ham co tien to EthIf_Lsn_ va EthIf_SetTestHooks/SetLinkHook la rieng cho bai hoc.
 *
 * Phu thuoc: EthIf.h -> Eth_GeneralTypes.h, EthIf_Cbk.h, EthIf_Cfg.h
 *            EthIf.c -> Eth.h, EthTrcv.h, EthSM_Cbk.h
 */
#ifndef ETHIF_H
#define ETHIF_H

#include "Eth_GeneralTypes.h"
#include "EthIf_Cbk.h"
#include "EthIf_Cfg.h"

#define ETHIF_MODULE_ID   65U

/* ================= API chuan (SWS EthIf) ================= */
void              EthIf_Init(const EthIf_ConfigType *CfgPtr);

/* ACTIVE: EthTrcv ACTIVE truoc, Eth controller ACTIVE sau. DOWN: nguoc lai.
 * Nhieu EthIfCtrl (VLAN) chung 1 Eth controller: controller vat ly chi DOWN khi tat ca deu DOWN. */
Std_ReturnType    EthIf_SetControllerMode(uint8 CtrlIdx, Eth_ModeType CtrlMode);
Std_ReturnType    EthIf_GetControllerMode(uint8 CtrlIdx, Eth_ModeType *CtrlModePtr);

void              EthIf_GetPhysAddr(uint8 CtrlIdx, uint8 *PhysAddrPtr);
Std_ReturnType    EthIf_GetVlanId(uint8 CtrlIdx, uint16 *VlanIdPtr);

/* Xin buffer gui. BufPtr tro vao payload (sau header Ethernet va sau VLAN tag neu co). */
BufReq_ReturnType EthIf_ProvideTxBuffer(uint8 CtrlIdx, Eth_FrameType FrameType, uint8 Priority,
                                        Eth_BufIdxType *BufIdxPtr, uint8 **BufPtr, uint16 *LenBytePtr);
/* Gui buffer da xin. PhysAddrPtr = MAC dich. LenByte = 0: tra buffer, khong gui. */
Std_ReturnType    EthIf_Transmit(uint8 CtrlIdx, Eth_BufIdxType BufIdx, Eth_FrameType FrameType,
                                 boolean TxConfirmation, uint16 LenByte, const uint8 *PhysAddrPtr);

/* Doc / ghi thanh ghi PHY. CtrlIdx = Eth controller, TrcvIdx = dia chi PHY tren bus MDIO */
Std_ReturnType    EthIf_ReadMii(uint8 CtrlIdx, uint8 TrcvIdx, uint8 RegIdx, uint16 *RegValPtr);
Std_ReturnType    EthIf_WriteMii(uint8 CtrlIdx, uint8 TrcvIdx, uint8 RegIdx, uint16 RegVal);

/* Polling: lay toi da RxFramesPerCall frame (chua init: 8 frame, chi goi test hook) */
void              EthIf_MainFunctionRx(void);
/* Polling: xac nhan frame da gui (Eth_TxConfirmation -> EthIf_TxConfirmation -> owner) */
void              EthIf_MainFunctionTx(void);
/* Polling (~100 ms): theo doi link, dong bo toc do MAC, bao EthSM */
void              EthIf_MainFunctionState(void);

/* ================= Rieng cho bai hoc (KHONG co trong SWS) ================= */

/* Hook xem moi frame nhan (truoc khi phan phoi) va moi TxConfirmation. Bai 8, 9, 10 dung. */
typedef void (*EthIf_TestRxHookType)(uint8 CtrlIdx, Eth_FrameType FrameType, boolean IsBroadcast,
                                     const uint8 *PhysAddrPtr, const Eth_DataType *DataPtr, uint16 LenByte);
typedef void (*EthIf_TestTxConfHookType)(uint8 CtrlIdx, Eth_BufIdxType BufIdx, Std_ReturnType Result);
void EthIf_SetTestHooks(EthIf_TestRxHookType RxHook, EthIf_TestTxConfHookType TxConfHook);

/* Hook bao link doi, goi SAU EthSM_TrcvLinkStateChg. Bai 10 dung lam "EthSM thu nho". */
void EthIf_SetLinkHook(EthIf_UlTrcvLinkStateChgType LinkHook);

/* Dang ky / go owner cho 1 EtherType luc chay. Trong AUTOSAR viec nay la cau hinh tinh. */
Std_ReturnType EthIf_Lsn_RegisterFrameOwner(Eth_FrameType FrameType, EthIf_UlRxIndicationType RxInd,
                                            EthIf_UlTxConfirmationType TxConf);
Std_ReturnType EthIf_Lsn_UnregisterFrameOwner(Eth_FrameType FrameType);
/* Tra owner cua EtherType (ETHIF_OWNER_NONE neu khong co). Bai 10.4 so sanh voi ham cua nguoi hoc */
uint8          EthIf_Lsn_FindOwner(Eth_FrameType FrameType);

typedef struct
{
  uint32 rxTotal;          /* frame Eth giao cho EthIf (sau khi da init) */
  uint32 rxIpv4, rxArp, rxIpv6, rxVlan, rxOther;   /* dem theo EtherType (truoc khi tim owner) */
  uint32 rxNoOwner;        /* khong co owner -> bo */
  uint32 rxCtrlDown;       /* EthIfCtrl khong ACTIVE / VLAN khong cau hinh -> bo */
  uint32 rxPerOwner[ETHIF_MAX_OWNERS];
  uint32 txPerOwner[ETHIF_MAX_OWNERS];
  uint32 txBusy;           /* Eth_ProvideTxBuffer tra BUSY */
  uint32 txConfOk, txConfErr;
  uint32 linkUp, linkDown; /* so lan EthIf bao link len / xuong */
  uint32 speedSync;        /* so lan goi Eth_Stm32_SetSpeedDuplex */
  uint32 detErrors;
  uint16 lastNoOwnerType;  /* EtherType cuoi cung bi bo vi khong co owner */
  uint8  linkState[ETHIF_MAX_CTRLS];   /* link EthIf da bao len tren (0 = DOWN, 1 = ACTIVE) */
  uint8  ctrlMode[ETHIF_MAX_CTRLS];    /* 0 = DOWN, 1 = ACTIVE */
  /* Bai 17 (chi tang khi co switch hook) */
  uint32 swUplinkRx;       /* frame tu Eth controller giao cho switch (UplinkRx tra TRUE) */
  uint32 swHostRx;         /* frame switch giao toi host port (EthIf_Lsn_HostRxIndication) */
  uint32 swRxTagErr;       /* EthSwt_EthRxProcessFrame tra E_NOT_OK -> bo */
  uint32 swTxInternal;     /* frame host gui ma switch khong dua ra cong vat ly (chi toi cong noi bo) */
} EthIf_Lsn_StatsType;

const EthIf_Lsn_StatsType *EthIf_Lsn_GetStats(void);
void EthIf_Lsn_ResetStats(void);

/* ---------------- Switch (bai 17: docs/lesson17-ethswt.html) ----------------
 * Thay cho cau hinh tinh EthIfSwitch: EthIf goi EthSwt qua bang con tro ham nay.
 * Mac dinh NULL_PTR (EthIf_Init xoa): bai 8-12 chay y nhu cu, khong ham nao duoi day duoc goi.
 *
 * Mach khong co switch IC: EthSwt la switch MEM chay trong MCU, cong vat ly (uplink) chinh la
 * Eth controller, con "host port" la duong noi bo toi EthIf. Vi vay can them 2 diem moc rieng:
 *   UplinkRx : frame tu Eth controller (day) -> switch. TRUE = switch nhan frame, EthIf khong phan phoi.
 *   HostTx   : frame host gui (da qua TxProcessFrame) -> switch. TRUE = switch muon gui frame ra
 *              cong vat ly: EthIf goi Eth_Transmit voi *LenBytePtr (switch da bo tail tag).
 *              FALSE = frame chi di toi cong noi bo: EthIf tra buffer Eth, khong gui.
 * Cac ham con lai mang ten va y nghia nhu SWS EthSwt (EthIf goi khi co quan ly frame):
 *   RxProcessFrame / RxFinishedIndication  = EthSwt_EthRxProcessFrame / EthSwt_EthRxFinishedIndication
 *   TxAdaptBufferLength / TxProcessFrame / TxFinishedIndication = EthSwt_EthTx...
 */
typedef struct
{
  boolean        (*UplinkRx)(uint8 EthCtrlIdx, Eth_FrameType FrameType, boolean IsBroadcast,
                             const uint8 *PhysAddrPtr, const Eth_DataType *DataPtr, uint16 LenByte);
  Std_ReturnType (*RxProcessFrame)(uint8 CtrlIdx, Eth_BufIdxType BufIdx, const uint8 **DataPtr,
                                   uint16 *LengthPtr, boolean *IsMgmtFrameOnlyPtr);
  Std_ReturnType (*RxFinishedIndication)(uint8 CtrlIdx, Eth_BufIdxType BufIdx);
  Std_ReturnType (*TxAdaptBufferLength)(uint16 *LengthPtr);
  Std_ReturnType (*TxProcessFrame)(uint8 CtrlIdx, Eth_BufIdxType BufIdx, uint8 **DataPtr, uint16 *LengthPtr);
  boolean        (*HostTx)(uint8 EthCtrlIdx, Eth_BufIdxType BufIdx, Eth_FrameType FrameType,
                           const uint8 *DstMacPtr, const uint8 *DataPtr, uint16 *LenBytePtr);
  Std_ReturnType (*TxFinishedIndication)(uint8 CtrlIdx, Eth_BufIdxType BufIdx);
} EthIf_Lsn_SwitchHooksType;

/* Gan / go switch (NULL_PTR = khong co switch). Goi sau EthIf_Init. */
void EthIf_Lsn_SetSwitchHooks(const EthIf_Lsn_SwitchHooksType *Hooks);

/* Switch giao 1 frame ra host port. DataPtr/LenByte gom ca tail tag (neu switch dung tag);
 * EthIf goi RxProcessFrame de bo tag, phan phoi theo EtherType nhu EthIf_RxIndication, roi
 * goi RxFinishedIndication. EthCtrlIdx = Eth controller noi voi host port, BufIdx do switch dat. */
void EthIf_Lsn_HostRxIndication(uint8 EthCtrlIdx, Eth_BufIdxType BufIdx, Eth_FrameType FrameType,
                                boolean IsBroadcast, const uint8 *PhysAddrPtr, const Eth_DataType *DataPtr,
                                uint16 LenByte);

#endif /* ETHIF_H */
