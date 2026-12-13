/* 角色装饰（贴纸）：RGB565A8 位图 + 摆放参数。坐标单位为 Kobi 引擎单位（身体半径 100），y 向下，相对身体中心 */
#pragma once
#include <stdint.h>
#include "kobi_deco_catalog.h"
typedef struct {
    const char *id, *name;
    const uint8_t *map;     /* w*h*2 RGB565（小端）后接 w*h A8 */
    int w, h;
    float w_units;          /* 贴纸宽度（单位） */
    float ax, ay;           /* 贴纸上的锚点（0..1） */
    float px, py;           /* 锚点相对身体中心的位置（单位） */
    float rot;              /* 旋转（度） */
} kobi_deco_t;
extern const kobi_deco_t KOBI_DECOS[KOBI_DECO_N];
