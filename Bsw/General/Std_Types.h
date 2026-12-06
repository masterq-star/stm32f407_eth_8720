/*
 * Std_Types.h - Kieu du lieu chuan AUTOSAR (tap con cua SWS Standard Types + Platform Types).
 *
 * Trong AUTOSAR that, uint8/uint16/boolean nam o Platform_Types.h va Compiler.h.
 * O day gop chung vao mot file cho gon (STM32F407: Cortex-M4, 32 bit, little endian).
 */
#ifndef STD_TYPES_H
#define STD_TYPES_H

#include <stdint.h>
#include <stddef.h>

/* ---------- Platform types (Platform_Types.h) ---------- */
typedef uint8_t   uint8;
typedef uint16_t  uint16;
typedef uint32_t  uint32;
typedef uint64_t  uint64;
typedef int8_t    sint8;
typedef int16_t   sint16;
typedef int32_t   sint32;
typedef int64_t   sint64;
typedef float     float32;
typedef double    float64;
typedef uint8     boolean;

#ifndef TRUE
#define TRUE   ((boolean)1U)
#endif
#ifndef FALSE
#define FALSE  ((boolean)0U)
#endif

/* ---------- Compiler.h (rut gon) ---------- */
#ifndef NULL_PTR
#define NULL_PTR  ((void *)0)
#endif

/* ---------- Std_Types ---------- */
/* Std_ReturnType: E_OK / E_NOT_OK. Module co the dinh nghia them ma loi tu 0x02..0x3F */
typedef uint8 Std_ReturnType;

#ifndef STATUSTYPEDEFINED
#define STATUSTYPEDEFINED
#define E_OK       ((Std_ReturnType)0x00U)
typedef unsigned char StatusType;   /* OSEK compliance */
#endif
#define E_NOT_OK   ((Std_ReturnType)0x01U)

#define STD_HIGH    0x01U
#define STD_LOW     0x00U
#define STD_ACTIVE  0x01U
#define STD_IDLE    0x00U
#define STD_ON      0x01U
#define STD_OFF     0x00U

/* Thong tin phien ban, tra ve boi <Module>_GetVersionInfo() */
typedef struct
{
  uint16 vendorID;
  uint16 moduleID;
  uint8  sw_major_version;
  uint8  sw_minor_version;
  uint8  sw_patch_version;
} Std_VersionInfoType;

#endif /* STD_TYPES_H */
