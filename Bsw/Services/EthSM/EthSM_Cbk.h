/*
 * EthSM_Cbk.h - Callback ma EthIf va TcpIp goi len EthSM. Bai 11.
 *
 * LUU Y phien ban: o R4.0-R4.2 tham so dau la CtrlIdx (chi so EthIfCtrl). Mot so ban moi hon doi
 * thanh NetworkHandleType hoac them EthSM_CtrlModeIndication. Du an dung CtrlIdx; EthSM tu anh xa
 * CtrlIdx -> network theo cau hinh.
 */
#ifndef ETHSM_CBK_H
#define ETHSM_CBK_H

#include "Eth_GeneralTypes.h"
#include "TcpIp_GeneralTypes.h"

/* EthIf bao link vat ly doi (sau khi da dong bo toc do MAC) */
void EthSM_TrcvLinkStateChg(uint8 CtrlIdx, EthTrcv_LinkStateType TransceiverLinkState);

/* TcpIp bao trang thai cua no doi (ONLINE khi co IP, OFFLINE khi da dong xong...) */
void EthSM_TcpIpModeIndication(uint8 CtrlIdx, TcpIp_StateType TcpIpState);

#endif /* ETHSM_CBK_H */
