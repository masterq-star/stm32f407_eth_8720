/*
 * EthSwt_Cfg.h - Kieu du lieu va cau hinh tinh cua EthSwt (switch MEM). Bai 17: docs/lesson17-ethswt.html
 *
 * Mach STM32F407 + LAN8720A KHONG co switch IC. EthSwt o day la mot switch 4 cong chay bang phan mem
 * trong MCU (xem EthSwt.h). Cong:
 *   P0 Host   : "CPU port" - noi toi EthIf/TcpIp (lwIP, IP 192.168.0.110, MAC cua Eth controller)
 *   P1 Uplink : cong vat ly = Eth controller + LAN8720A (day cap toi PC/switch nha)
 *   P2 VEcuA  : cong noi bo, gan "ECU ao A" cua bai hoc (MAC/IP do bai hoc dat)
 *   P3 VEcuB  : cong noi bo, gan "ECU ao B"
 *
 * Doi chieu ECUC SWS EthSwt (ten container co the khac giua R4.x va R20+, hay xem ban ban dung):
 *   EthSwtConfig (EthSwtIdx, ...)               -> EthSwt_ConfigType (chi 1 switch)
 *   EthSwtPort (EthSwtPortIdx, vai tro cong host/uplink, tham chieu EthTrcv cua cong,
 *               EthSwtPortMacLearning, VLAN mac dinh ...)   -> EthSwt_PortConfigType
 *   Bang ARL tinh / tuoi ARL                    -> EthSwt_ConfigType.StaticArl, ArlAgingTimeS
 *
 * Kieu EthSwt_* duoi day la TAP CON cua kieu trong SWS (trong AUTOSAR chung nam o Eth_GeneralTypes.h).
 * Ten va gia tri lay theo SWS khi chac chan; cac kieu co tien to EthSwt_Lsn_ la rieng cua bai hoc.
 */
#ifndef ETHSWT_CFG_H
#define ETHSWT_CFG_H

#include "Eth_GeneralTypes.h"

/* ===================== Kieu du lieu (tap con SWS) ===================== */

/* Che do hoc MAC cua 1 cong (EthSwt_MacLearningType) */
typedef enum
{
  ETHSWT_MACLEARNING_HWDISABLED = 0,   /* khong hoc */
  ETHSWT_MACLEARNING_HWENABLED  = 1,   /* "phan cung" switch tu hoc (o day: loi switch mem) */
  ETHSWT_MACLEARNING_SWENABLED  = 2    /* phan mem hoc; switch mem coi nhu HWENABLED */
} EthSwt_MacLearningType;

/* 1 dong bang ARL: MAC + VLAN -> cong (EthSwt_MacVlanType) */
typedef struct
{
  uint8  MacAddr[6];
  uint16 VlanId;
  uint8  SwitchPort;
} EthSwt_MacVlanType;

/* Thong tin quan ly kem frame: switch nao, cong nao (EthSwt_MgmtInfoType) */
typedef struct
{
  uint8 SwitchIdx;
  uint8 SwitchPortIdx;
} EthSwt_MgmtInfoType;

/* Port mirroring. SWS R19-11+ co cau truc lon hon (loc MAC/VLAN, re-tag, double-tag...);
 * o day chi giu cac truong co y nghia cho switch mem. */
typedef struct
{
  uint8  TrafficDirectionIngressBitMask;  /* bit n = 1: sao chep frame DI VAO cong n */
  uint8  TrafficDirectionEgressBitMask;   /* bit n = 1: sao chep frame DI RA cong n */
  uint8  CapturePortIdx;                  /* cong nhan ban sao */
  uint16 MirroringPacketDivider;          /* 1 = moi frame, N = 1 trong N frame (0 coi nhu 1) */
} EthSwt_PortMirrorCfgType;

typedef enum
{
  PORT_MIRRORING_DISABLED = 0,
  PORT_MIRRORING_ENABLED  = 1
} EthSwt_PortMirrorStateType;

/* Vai tro cong (rieng cho switch mem) */
typedef enum
{
  ETHSWT_LSN_PORT_HOST    = 0,   /* cong CPU: giao frame cho EthIf (EthIf_Lsn_HostRxIndication) */
  ETHSWT_LSN_PORT_PHY     = 1,   /* cong vat ly: gui/nhan qua Eth controller + EthTrcv */
  ETHSWT_LSN_PORT_VIRTUAL = 2    /* cong noi bo: endpoint do bai hoc gan (EthSwt_Lsn_AttachPort) */
} EthSwt_Lsn_PortRoleType;

/* ===================== Cau hinh ===================== */

#define ETHSWT_DEV_ERROR_DETECT       STD_ON
#define ETHSWT_MODULE_ID              89U      /* EthSwt trong danh sach module AUTOSAR (thuong la 89) */

#define ETHSWT_MAX_SWITCHES           1U
#define EthSwtConf_EthSwtConfig_Switch0   0U

#define ETHSWT_NUM_PORTS              4U       /* toi da 8 (mat na cong la uint8) */
#define EthSwtConf_EthSwtPort_Host    0U
#define EthSwtConf_EthSwtPort_Uplink  1U
#define EthSwtConf_EthSwtPort_VEcuA   2U
#define EthSwtConf_EthSwtPort_VEcuB   3U

#define ETHSWT_TRCV_NONE              0xFFU
#define ETHSWT_PORT_NONE              0xFFU

/* Bang ARL. Switch IC that co 1k..16k dong; LAN nha + 2 ECU ao: 32 dong la du */
#define ETHSWT_ARL_SIZE               32U
#define ETHSWT_ARL_AGING_DEFAULT_S    300U     /* 802.1D khuyen nghi 300 s; bai hoc ha xuong de quan sat */

/* Bang VLAN (VID -> mat na cong thanh vien) */
#define ETHSWT_MAX_VLANS              4U
#define ETHSWT_DEFAULT_VID            1U

/* Tail tag 1 byte giua switch va host (mo phong kieu tag cua mot so chip, vi du dong Microchip KSZ;
 * dinh dang that xem datasheet chip):
 *   Rx (switch -> host): byte cuoi = so cong vao (0..ETHSWT_NUM_PORTS-1)
 *   Tx (host -> switch): byte cuoi = mat na cong ra, 0 = de switch tra ARL nhu binh thuong */
#define ETHSWT_TAIL_TAG_LEN           1U

/* Hang doi frame noi bo (giao cho host / cong ao khi dang o trong mot lan giao khac) */
#define ETHSWT_QUEUE_LEN              4U
#define ETHSWT_FRAME_MAX_LEN          1524U    /* 14 + 4 (VLAN) + 1500 + tail tag, lam tron boi so 4 */
#define ETHSWT_QUEUE_PER_MAIN         4U       /* so frame xu ly moi EthSwt_MainFunction */

/* Cau hinh 1 cong (EthSwtPort) */
typedef struct
{
  uint8  Role;          /* EthSwt_Lsn_PortRoleType */
  uint8  EthCtrlIdx;    /* HOST/PHY: Eth controller noi toi */
  uint8  TrcvIdx;       /* PHY: EthTrcv cua cong; ETHSWT_TRCV_NONE neu khong co */
  uint16 Pvid;          /* VLAN gan cho frame khong tag di vao cong (port VLAN ID) */
  uint8  MacLearning;   /* EthSwt_MacLearningType luc khoi tao */
} EthSwt_PortConfigType;

typedef struct
{
  const EthSwt_PortConfigType *Port;
  uint8                        NumPorts;
  const EthSwt_MacVlanType    *StaticArl;      /* dong ARL tinh them (ngoai MAC host tu dong) */
  uint8                        NumStaticArl;
  uint16                       ArlAgingTimeS;  /* 0 = khong lao hoa */
  boolean                      HostMacStatic;  /* TRUE: them dong tinh (MAC Eth controller, Pvid, Host) */
  boolean                      UplinkPromiscuous; /* TRUE: mo bo loc MAC cua Eth (nhan frame cho ECU ao) */
} EthSwt_ConfigType;

extern const EthSwt_ConfigType EthSwt_Config;

#endif /* ETHSWT_CFG_H */
