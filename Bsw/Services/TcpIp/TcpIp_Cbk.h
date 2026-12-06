/*
 * TcpIp_Cbk.h - Callback EthIf goi len TcpIp (TcpIp la owner cua EtherType 0x0800 va 0x0806). Bai 10.
 * Chu ky giong <User>_RxIndication trong SWS EthIf (CtrlIdx = chi so EthIfCtrl).
 */
#ifndef TCPIP_CBK_H
#define TCPIP_CBK_H

#include "Eth_GeneralTypes.h"

void TcpIp_RxIndication(uint8 CtrlIdx, Eth_FrameType FrameType, boolean IsBroadcast,
                        const uint8 *PhysAddrPtr, const uint8 *DataPtr, uint16 LenByte);

#endif /* TCPIP_CBK_H */
