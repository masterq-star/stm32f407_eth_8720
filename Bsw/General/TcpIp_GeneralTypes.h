/*
 * TcpIp_GeneralTypes.h - Kieu du lieu dung chung giua TcpIp, SoAd, EthSM (tap con, theo AUTOSAR R4.x).
 * Bai 10-12. Ten giu theo SWS TcpIp; gia tri so cua enum la tu chon (khong dung de trao doi giua ECU).
 */
#ifndef TCPIP_GENERALTYPES_H
#define TCPIP_GENERALTYPES_H

#include "ComStack_Types.h"

/* Chi so socket do TcpIp cap (TcpIp_SoAdGetSocket) */
typedef uint16 TcpIp_SocketIdType;
#define TCPIP_SOCKETID_INVALID   ((TcpIp_SocketIdType)0xFFFFU)

/* Chi so dia chi IP cuc bo (TcpIpLocalAddr). Du an chi co 1 dia chi: 0 */
typedef uint8 TcpIp_LocalAddrIdType;
#define TCPIP_LOCALADDRID_ANY    ((TcpIp_LocalAddrIdType)0xFFU)
#define TCPIP_PORT_ANY           ((uint16)0x0000U)

/* Trang thai TcpIp cua mot controller EthIf */
typedef enum
{
  TCPIP_STATE_ONLINE   = 0,   /* co IP, gui/nhan binh thuong */
  TCPIP_STATE_ONHOLD   = 1,   /* tam dung (vi du rot link), giu IP va socket */
  TCPIP_STATE_OFFLINE  = 2,   /* khong giao tiep, khong co IP */
  TCPIP_STATE_STARTUP  = 3,   /* da duoc yeu cau ONLINE, dang cho IP (DHCP...) */
  TCPIP_STATE_SHUTDOWN = 4    /* dang dong */
} TcpIp_StateType;

/* Ho dia chi */
typedef uint16 TcpIp_DomainType;
#define TCPIP_AF_INET    ((TcpIp_DomainType)0x02U)
#define TCPIP_AF_INET6   ((TcpIp_DomainType)0x1CU)

/* Giao thuc tang 4 (gia tri = so giao thuc IP) */
typedef enum
{
  TCPIP_IPPROTO_TCP = 0x06,
  TCPIP_IPPROTO_UDP = 0x11
} TcpIp_ProtocolType;

/* Dia chi socket "chung": chi co truong domain. Ep kieu sang TcpIp_SockAddrInetType khi domain = AF_INET */
typedef struct
{
  TcpIp_DomainType domain;
} TcpIp_SockAddrType;

/* Dia chi IPv4 + cong. LECH/LUU Y: o du an nay port theo thu tu byte cua CPU, addr[0] giu nguyen
 * cach lwIP luu (ip4_addr_t.addr, tuc byte mang nam theo thu tu bo nho). Xem SWS ban ban dung. */
typedef struct
{
  TcpIp_DomainType domain;
  uint16           port;
  uint32           addr[1];
} TcpIp_SockAddrInetType;

/* Su kien TcpIp bao len SoAd (SoAd_TcpIpEvent) */
typedef enum
{
  TCPIP_TCP_RESET        = 0x01,  /* ket noi bi reset / loi, socket da giai phong */
  TCPIP_TCP_CLOSED       = 0x02,  /* ket noi da dong xong sau TcpIp_Close */
  TCPIP_TCP_FIN_RECEIVED = 0x03,  /* ben kia dong chieu gui (FIN) */
  TCPIP_UDP_CLOSED       = 0x04
} TcpIp_EventType;

/* Trang thai dia chi IP cuc bo (SoAd_LocalIpAddrAssignmentChg) */
typedef enum
{
  TCPIP_IPADDR_STATE_ASSIGNED   = 0x00,
  TCPIP_IPADDR_STATE_ONHOLD     = 0x01,
  TCPIP_IPADDR_STATE_UNASSIGNED = 0x02
} TcpIp_IpAddrStateType;

#endif /* TCPIP_GENERALTYPES_H */
