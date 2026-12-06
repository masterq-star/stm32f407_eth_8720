/*
 * app_main.h - Diem vao duy nhat cua code tu viet. main.c chi goi 2 ham nay.
 */
#ifndef APP_MAIN_H
#define APP_MAIN_H

#include <stdbool.h>

/* Goi 1 lan trong USER CODE 2, sau MX_LWIP_Init() */
void App_Init(void);

/* Goi lien tuc trong vong while(1), USER CODE 3 */
void App_MainFunction(void);

/*
 * Bat/tat phan chay nen: MX_LWIP_Process (nhan goi, timer, kiem tra link moi 100 ms) va EthDiag.
 * Bai 1: tat de bit latched-low cua BSR khong bi doc mat.
 * Bai 3: tat de khong ai lay goi ra khoi vong descriptor Rx -> thay DMA bi "het cho".
 * Trong luc tat, ping se mat goi.
 */
void App_SetNetworkStackRunning(bool enable);

#endif /* APP_MAIN_H */
