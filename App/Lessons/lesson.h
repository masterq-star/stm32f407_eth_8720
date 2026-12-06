/*
 * lesson.h - Interface chung ma moi bai thuc hanh phai co.
 */
#ifndef LESSON_H
#define LESSON_H

#include <stdint.h>

typedef struct
{
  uint8_t     id;              /* so bai, trung voi docs/lessonNN-*.html */
  const char *name;
  void      (*init)(void);     /* goi 1 lan sau khi ETH + lwIP da khoi tao */
  void      (*mainFunction)(void); /* goi moi vong lap chinh, khong duoc block lau */
} Lesson_t;

#endif /* LESSON_H */
