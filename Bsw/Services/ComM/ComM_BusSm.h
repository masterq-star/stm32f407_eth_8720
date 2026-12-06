/*
 * ComM_BusSm.h - Callback ma cac Bus State Manager (CanSM, EthSM...) goi len ComM. Bai 11.
 *
 * LUU Y phien ban: o R4.x tham so thu hai la CON TRO (ComM_ModeType *ComMode); mot so ban moi hon
 * truyen theo gia tri. Kiem tra SWS ban ban dung.
 */
#ifndef COMM_BUSSM_H
#define COMM_BUSSM_H

#include "ComM_Types.h"

void ComM_BusSM_ModeIndication(NetworkHandleType Channel, ComM_ModeType *ComMode);

#endif /* COMM_BUSSM_H */
