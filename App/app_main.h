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
 * Tam dung moi thu dang doc PHY o nen (lwIP link check moi 100 ms va EthDiag moi 500 ms).
 * Can cho cac thi nghiem ma mot lan doc la lam mat thong tin, vi du bit latched-low cua BSR.
 * Trong luc tam dung, lwIP cung khong chay: ping se mat goi.
 */
void App_SetBackgroundPhyPolling(bool enable);

#endif /* APP_MAIN_H */
