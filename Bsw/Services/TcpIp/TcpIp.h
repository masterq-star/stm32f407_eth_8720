/*
 * TcpIp.h - Lop "TcpIp" AUTOSAR boc lwIP co san. Bai 10 (duong frame), 11 (che do), 12 (socket).
 * Docs: lesson10-ethif.html, lesson11-ethsm-comm.html, lesson12-soad-pdur.html
 *
 * DAY LA MOT LOP BOC DE HOC, KHONG PHAI TcpIp AUTOSAR THAT:
 *   - IP/ARP/ICMP/UDP/TCP/DHCP do lwIP 2.1.2 (NO_SYS = 1) lam. TcpIp chi:
 *       + noi lwIP voi EthIf: gnetif.linkoutput -> EthIf_ProvideTxBuffer/EthIf_Transmit,
 *         TcpIp_RxIndication -> dung lai frame trong pbuf -> gnetif.input;
 *       + thay MX_LWIP_Process: TcpIp_MainFunction goi sys_check_timeouts va bat/tat netif link
 *         theo TcpIp_RequestComMode (do EthSM hoac bai 10 goi);
 *       + cung cap API socket theo kieu SWS TcpIp cho SoAd (bai 12) tren lwIP raw API.
 *   - Gan voi bien toan cuc gnetif cua CubeMX (1 netif = 1 EthIfCtrl).
 *
 * Ten ham bam SWS TcpIp R4.x; khac biet ghi "LECH SWS":
 *   - TcpIp_TcpTransmit chi ho tro DataPtr != NULL (khong dung SoAd_CopyTxData).
 *   - TcpIp_UdpTransmit / TcpIp_TcpTransmit tra Std_ReturnType.
 *   - TcpIp_Close cua TCP thuc hien tre trong TcpIp_MainFunction (tranh goi lwIP tu trong callback).
 *
 * Phu thuoc: TcpIp.c -> lwIP, EthIf.h, EthSM_Cbk.h, SoAd_Cbk.h
 */
#ifndef TCPIP_H
#define TCPIP_H

#include "TcpIp_GeneralTypes.h"
#include "TcpIp_Cbk.h"

/* ---------- Cau hinh (thay cho TcpIp_Cfg) ---------- */
#define TCPIP_MAX_SOCKETS        6U       /* socket UDP + TCP (listen + ket noi) */
#define TCPIP_LOCAL_ADDR_ID      0U       /* TcpIpLocalAddr duy nhat: dia chi cua gnetif */
#define TCPIP_UDP_RX_TMP_LEN     1500U    /* gom pbuf chuoi thanh 1 khoi truoc khi goi SoAd_RxIndication */

typedef struct
{
  uint8   EthIfCtrlIdx;   /* controller EthIf ma netif nay dung */
  boolean UseDhcp;        /* TRUE: OFFLINE thi tra IP (dhcp_release_and_stop), ONLINE thi dhcp_start */
} TcpIp_ConfigType;

extern const TcpIp_ConfigType TcpIp_Config;

/* ================= API chuan (tap con) ================= */
void           TcpIp_Init(const TcpIp_ConfigType *ConfigPtr);
/* EthSM goi: ONLINE / ONHOLD / OFFLINE. Ket qua bao lai qua EthSM_TcpIpModeIndication */
Std_ReturnType TcpIp_RequestComMode(uint8 CtrlIdx, TcpIp_StateType State);
void           TcpIp_MainFunction(void);

Std_ReturnType TcpIp_SoAdGetSocket(TcpIp_DomainType Domain, TcpIp_ProtocolType Protocol, TcpIp_SocketIdType *SocketIdPtr);
Std_ReturnType TcpIp_Bind(TcpIp_SocketIdType SocketId, TcpIp_LocalAddrIdType LocalAddrId, uint16 *PortPtr);
Std_ReturnType TcpIp_TcpListen(TcpIp_SocketIdType SocketId, uint16 MaxChannels);
Std_ReturnType TcpIp_Close(TcpIp_SocketIdType SocketId, boolean Abort);
Std_ReturnType TcpIp_UdpTransmit(TcpIp_SocketIdType SocketId, const uint8 *DataPtr,
                                 const TcpIp_SockAddrType *RemoteAddrPtr, uint16 TotalLength);
Std_ReturnType TcpIp_TcpTransmit(TcpIp_SocketIdType SocketId, const uint8 *DataPtr,
                                 uint32 AvailableLength, boolean ForceRetrieve);
/* SoAd bao da tieu thu Length byte nhan qua TCP -> mo cua so nhan (tcp_recved) */
Std_ReturnType TcpIp_TcpReceived(TcpIp_SocketIdType SocketId, uint32 Length);
/* IP cuc bo (IpAddrPtr: TcpIp_SockAddrInetType), NetmaskPtr: so bit (CIDR) */
Std_ReturnType TcpIp_GetIpAddr(TcpIp_LocalAddrIdType LocalAddrId, TcpIp_SockAddrType *IpAddrPtr,
                               uint8 *NetmaskPtr, TcpIp_SockAddrType *DefaultRouterPtr);

/* ================= Rieng cho bai hoc ================= */
typedef struct
{
  TcpIp_StateType state;
  uint32 ipAddr;          /* IPv4 hien tai (thu tu lwIP), 0 = chua co */
  uint32 rxFrames;        /* frame tu EthIf da dua vao lwIP */
  uint32 rxDropped;       /* het pbuf / OFFLINE / lwIP tu choi */
  uint32 txFrames;        /* frame lwIP gui qua EthIf_Transmit */
  uint32 txBusy;          /* EthIf_ProvideTxBuffer BUSY (ke ca sau khi thu lai) */
  uint32 txErrors;        /* loi khac khi gui */
  uint32 modeRequests;    /* so lan TcpIp_RequestComMode */
  uint32 socketsUsed;
} TcpIp_Lsn_DiagType;

const TcpIp_Lsn_DiagType *TcpIp_Lsn_GetDiag(void);

#endif /* TCPIP_H */
