/*
 * app_main.c - Chay lwIP, bien chan doan, va bai thuc hanh duoc chon bang LESSON_ID.
 */
#include "app_main.h"
#include "lesson_select.h"
#include "lesson.h"
#include "eth_diag.h"
#include "lwip.h"
#include <stddef.h>

#include "L01_Mdio/l01_mdio.h"

/* Bang dang ky bai: them bai moi = them 1 dong o day */
static const Lesson_t LESSONS[] =
{
  { 1, "MAC, PHY, RMII va MDIO", L01_Init, L01_MainFunction },
};

static const Lesson_t *s_lesson = NULL;
static bool s_bgPolling = true;

volatile uint32_t app_lesson_id = 0;   /* xem trong Live Expressions de biet bai nao dang chay */

void App_SetBackgroundPhyPolling(bool enable)
{
  s_bgPolling = enable;
}

void App_Init(void)
{
  EthDiag_Init();

  for (size_t i = 0; i < sizeof(LESSONS) / sizeof(LESSONS[0]); i++)
  {
    if (LESSONS[i].id == LESSON_ID)
    {
      s_lesson = &LESSONS[i];
    }
  }

  if (s_lesson != NULL)
  {
    app_lesson_id = s_lesson->id;
    s_lesson->init();
  }
}

void App_MainFunction(void)
{
  if (s_bgPolling)
  {
    /* NO_SYS=1: bat buoc goi lien tuc de nhan goi, chay timer (DHCP, ARP) va kiem tra link */
    MX_LWIP_Process();
    EthDiag_MainFunction();
  }

  if (s_lesson != NULL)
  {
    s_lesson->mainFunction();
  }
}
