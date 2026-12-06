/*
 * EthIf_Cfg.h - Cau hinh tinh cua EthIf (thay cho file sinh tu cong cu cau hinh). Bai 10.
 *
 * Doi chieu voi container ECUC trong SWS EthIf (ten co the khac chut it giua cac ban SWS):
 *   EthIfController (EthIfCtrlIdx, EthIfCtrlMtu, EthIfVlanId, tham chieu toi Eth controller /
 *     EthTrcv)                                    -> EthIf_CtrlConfigType
 *   EthIfFrameOwnerConfig (EthIfFrameType, EthIfOwner) -> EthIf_FrameOwnerConfigType
 *   EthIfRxIndicationConfig (ten ham <User>_RxIndication), chi so = EthIfOwner
 *                                                  -> EthIf_Config.RxIndication[]
 *   EthIfTxConfirmationConfig (<User>_TxConfirmation), chi so = EthIfOwner
 *                                                  -> EthIf_Config.TxConfirmation[]
 *   EthIfTrcvLinkStateChgConfig (<User>_TrcvLinkStateChg)
 *                                                  -> EthIf_Config.TrcvLinkStateChg[]
 *   EthIfMaxTxBufsTotal, EthIfRxIndicationIterations ... -> ETHIF_MAX_TX_BUFS, RxFramesPerCall
 */
#ifndef ETHIF_CFG_H
#define ETHIF_CFG_H

#include "Eth_GeneralTypes.h"

#define ETHIF_DEV_ERROR_DETECT       STD_ON

/* So controller EthIf. Moi controller EthIf = (1 Eth controller, 1 EthTrcv, VLAN tuy chon).
 * Mach chi co 1 controller vat ly, khong VLAN: 1 controller EthIf. Bai 13 noi ve VLAN. */
#define ETHIF_MAX_CTRLS              1U
#define EthIfConf_EthIfController_EthIfCtrl0   0U

/* So Eth controller vat ly toi da EthIf quan ly (phai >= ETH_MAX_CTRLS_SUPPORTED) */
#define ETHIF_MAX_ETH_CTRLS          1U

/* So buffer gui toi da moi Eth controller (>= ETH_TX_BUF_TOTAL cua Eth_Cfg.h) */
#define ETHIF_MAX_TX_BUFS            8U

/* Owner (module tang tren) duoc cau hinh tinh + so cho trong cho bai hoc dang ky luc chay */
#define ETHIF_OWNER_TCPIP            0U
#define ETHIF_NUM_STATIC_OWNERS      1U
#define ETHIF_MAX_DYN_OWNERS         2U    /* KHONG co trong SWS: cho EthIf_Lsn_RegisterFrameOwner */
#define ETHIF_MAX_OWNERS             (ETHIF_NUM_STATIC_OWNERS + ETHIF_MAX_DYN_OWNERS)
#define ETHIF_OWNER_NONE             0xFFU

/* EthIfCtrl khong co VLAN */
#define ETHIF_VLAN_NONE              0xFFFFU
/* EthIfCtrl khong co transceiver */
#define ETHIF_TRCV_NONE              0xFFU

/* EtherType hay gap */
#define ETHIF_FRAMETYPE_IPV4         0x0800U
#define ETHIF_FRAMETYPE_ARP          0x0806U
#define ETHIF_FRAMETYPE_VLAN         0x8100U
#define ETHIF_FRAMETYPE_IPV6         0x86DDU

/* Kieu ham callback cua module tang tren (User) */
typedef void (*EthIf_UlRxIndicationType)(uint8 CtrlIdx, Eth_FrameType FrameType, boolean IsBroadcast,
                                         const uint8 *PhysAddrPtr, const uint8 *DataPtr, uint16 LenByte);
typedef void (*EthIf_UlTxConfirmationType)(uint8 CtrlIdx, Eth_BufIdxType BufIdx, Std_ReturnType Result);
typedef void (*EthIf_UlTrcvLinkStateChgType)(uint8 CtrlIdx, EthTrcv_LinkStateType TrcvLinkState);

/* Mot controller EthIf */
typedef struct
{
  uint8  EthCtrlIdx;    /* Eth controller vat ly */
  uint8  EthTrcvIdx;    /* EthTrcv gan voi controller nay (ETHIF_TRCV_NONE neu khong co) */
  uint16 VlanId;        /* 0..4094, hoac ETHIF_VLAN_NONE = frame khong tag */
  uint16 Mtu;           /* MTU tang tren (khong gom header Ethernet / VLAN tag) */
} EthIf_CtrlConfigType;

/* Anh xa EtherType -> owner */
typedef struct
{
  Eth_FrameType FrameType;
  uint8         Owner;  /* chi so vao RxIndication[] / TxConfirmation[] */
} EthIf_FrameOwnerConfigType;

typedef struct
{
  const EthIf_CtrlConfigType          *Ctrl;
  uint8                                NumCtrls;
  const EthIf_FrameOwnerConfigType    *FrameOwner;
  uint8                                NumFrameOwners;
  const EthIf_UlRxIndicationType      *RxIndication;      /* NumOwners phan tu, NULL_PTR = khong co */
  const EthIf_UlTxConfirmationType    *TxConfirmation;    /* NumOwners phan tu, NULL_PTR = khong co */
  uint8                                NumOwners;
  const EthIf_UlTrcvLinkStateChgType  *TrcvLinkStateChg;  /* ngoai EthSM (EthSM luon duoc goi) */
  uint8                                NumTrcvLinkStateChg;
  uint8                                RxFramesPerCall;   /* so frame toi da moi EthIf_MainFunctionRx */
} EthIf_ConfigType;

extern const EthIf_ConfigType EthIf_Config;

#endif /* ETHIF_CFG_H */
