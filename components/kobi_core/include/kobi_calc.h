#pragma once
#include <stdbool.h>
#include <stddef.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_E
#define M_E 2.71828182845904523536
#endif
#ifdef __cplusplus
extern "C" {
#endif
/* 表达式语法：数字 + − × ÷ ^ ² % ( ) |x| π e Ans √x sin cos tan sin⁻¹ cos⁻¹ tan⁻¹ lg ln e^x log(a,b)=logₐb root(n,x)=ⁿ√x；
 * 支持隐式乘法和未闭合括号。出错返回 false（界面只显示「错误」）。 */
bool calc_eval(const char *s, bool deg, double ans, double *out);
/* 精确形式（分数 / π 倍数 / 根式）与小数；exact 为空表示整数或无精确形式 */
void calc_format(double v, bool prefer_dec, char *exact, size_t ce, char *dec, size_t cd);
typedef struct { int n; double x1, x2, delta, vx, vy; } calc_quad_t;
int calc_quadratic(double a, double b, double c, calc_quad_t *q);   /* a=0 返回 -1 */
#ifdef __cplusplus
}
#endif
