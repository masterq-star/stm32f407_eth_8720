/*
 * EthIf_Cbk.h - Callback ma Eth Driver goi len EthIf. Bai 8 (chu ky), bai 10 (EthIf day du).
 *
 * Chu ky theo AUTOSAR R4.4:
 *   - EthIf_RxIndication: CtrlIdx = Eth controller (vat ly), DataPtr tro vao payload (sau EtherType),
 *     PhysAddrPtr = MAC NGUON. Du lieu chi hop le trong luc ham dang chay.
 *     (SWS R4.4 khai bao DataPtr la Eth_DataType* khong const; o day dung const vi EthIf khong sua.)
 *   - EthIf_TxConfirmation: co tham so Result (R4.4 tro di; ban cu R4.2/4.3 chi co CtrlIdx, BufIdx).
 */
#ifndef ETHIF_CBK_H
#define ETHIF_CBK_H

#include "Eth_GeneralTypes.h"

void EthIf_RxIndication(uint8 CtrlIdx, Eth_FrameType FrameType, boolean IsBroadcast,
                        const uint8 *PhysAddrPtr, const Eth_DataType *DataPtr, uint16 LenByte);

void EthIf_TxConfirmation(uint8 CtrlIdx, Eth_BufIdxType BufIdx, Std_ReturnType Result);

#endif /* ETHIF_CBK_H */
