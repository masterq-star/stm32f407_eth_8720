/*
 * SoAd_Cbk.h - Callback TcpIp goi len SoAd. Bai 12.
 * Ten theo SWS SoAd/TcpIp R4.x. SoAd chua init (bai 10, 11) thi cac ham nay khong lam gi.
 */
#ifndef SOAD_CBK_H
#define SOAD_CBK_H

#include "TcpIp_GeneralTypes.h"

/* Du lieu nhan tren socket (UDP: 1 datagram; TCP: 1 doan cua dong byte) */
void           SoAd_RxIndication(TcpIp_SocketIdType SocketId, const TcpIp_SockAddrType *RemoteAddrPtr,
                                 const uint8 *BufPtr, uint16 Length);
/* Socket TCP listen nhan mot ket noi moi. Tra E_NOT_OK = tu choi (TcpIp se huy ket noi) */
Std_ReturnType SoAd_TcpAccepted(TcpIp_SocketIdType SocketId, TcpIp_SocketIdType SocketIdConnected,
                                const TcpIp_SockAddrType *RemoteAddrPtr);
/* Su kien TCP/UDP: RESET, CLOSED, FIN_RECEIVED, UDP_CLOSED */
void           SoAd_TcpIpEvent(TcpIp_SocketIdType SocketId, TcpIp_EventType Event);
/* Ben kia da xac nhan (ACK) Length byte gui qua TCP */
void           SoAd_TxConfirmation(TcpIp_SocketIdType SocketId, uint16 Length);
/* Dia chi IP cuc bo duoc cap / mat */
void           SoAd_LocalIpAddrAssignmentChg(TcpIp_LocalAddrIdType IpAddrId, TcpIp_IpAddrStateType State);

#endif /* SOAD_CBK_H */
