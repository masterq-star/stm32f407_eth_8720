/*
 * exercise.h - Khung cham bai tap code tren mach (dung chung cho moi bai).
 *
 * Moi bai co mot mang ket qua, vi du:
 *     volatile uint8_t l02_ex[EX_MAX];      xem trong Live Expressions
 *     volatile uint8_t l02_ex_done;         so bai tap da DAT
 * Gia tri moi o:
 *     0 = EX_NOT_RUN  chua chay kiem tra (dang cho du lieu, vi du chua co link)
 *     1 = EX_PASS     DAT
 *     2 = EX_FAIL     SAI: ham co tra ket qua nhung khong dung
 *     3 = EX_TODO     ham van con TODO (tra ve gia tri "chua lam")
 *
 * Quy uoc:
 *   - Ham TODO cua nguoi hoc tra ve mot gia tri dac biet (thuong la EX_UNIMPL_U32 / -1)
 *     khi chua viet, de bo cham phan biet "chua lam" voi "lam sai".
 *   - Kiem tra "offline" (vector thu co dap an san) chay mot lan trong LNN_Init va
 *     chay lai khi ghi lNN_cmd = 99. Kiem tra "online" (can du lieu that tu mang/PHY)
 *     chay trong LNN_MainFunction khi du dieu kien.
 *   - Bai tap khong bao gio duoc lam board treo hay mat mang khi con TODO.
 */
#ifndef EXERCISE_H
#define EXERCISE_H

#include <stdint.h>

#define EX_MAX        8U

#define EX_NOT_RUN    0U
#define EX_PASS       1U
#define EX_FAIL       2U
#define EX_TODO       3U

/* Gia tri tra ve mac dinh cua ham TODO chua viet */
#define EX_UNIMPL_U32 0xDEADBEEFUL
#define EX_UNIMPL_U16 0xDEADU
#define EX_UNIMPL_I32 (-1)

/* Ghi ket qua: unimpl != 0 -> TODO; ok != 0 -> PASS; con lai FAIL */
static inline void Ex_Set(volatile uint8_t *slot, int unimpl, int ok)
{
  *slot = unimpl ? EX_TODO : (ok ? EX_PASS : EX_FAIL);
}

/* Dem so bai DAT trong mang ket qua */
static inline uint8_t Ex_CountPass(const volatile uint8_t *ex, uint32_t n)
{
  uint8_t c = 0U;
  for (uint32_t i = 0; i < n; i++)
  {
    if (ex[i] == EX_PASS) c++;
  }
  return c;
}

#endif /* EXERCISE_H */
