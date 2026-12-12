#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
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

/* 符号精确值（移植原型 calc-engine.js）：至多 4 项之和，项 = p/q × ⁿ√m × π^pi × e^e */
#define CALC_MAXT 4
typedef struct { int64_t p, q; int n; int64_t m; int pi, e; } calc_term_t;
typedef struct { double v; bool has_x; int nt; calc_term_t t[CALC_MAXT]; } calc_val_t;
bool calc_eval_x(const char *s, bool deg, const calc_val_t *ans, calc_val_t *out);
/* r4.3.2：calc_eval_x / calc_quad_x / calc_eval 需要大栈（每层括号约 5.5 KB）：宿主设置 runner 在大栈任务上同步执行 fn(arg)。
 * 不设置 = 直接在调用者栈上执行（主机测试、模拟器）。runner 必须串行（计算器内部有全局错误标志）。 */
void calc_set_runner(void (*run)(void (*fn)(void *), void *arg));
/* exact：精确形式文本（如 2−√3、(1+√5)/2、√3/2、π/4、−5/2）；无意义或过长时为空。dec：小数 */
void calc_present(const calc_val_t *v, bool prefer_dec, char *exact, size_t ce, char *dec, size_t cd);
typedef struct { int n; double x1, x2, delta, vx, vy; char s_x1[40], s_x2[40], s_delta[40], s_axis[40], s_vy[40]; } calc_quadx_t;
/* 系数为表达式字符串（有理数）；返回根个数，a=0 返回 -1，系数不是有理数返回 -2 */
int calc_quad_x(const char *a, const char *b, const char *c, calc_quadx_t *r);
/* r3：kind 0 = ±（变号），1 = 1/x（倒数）。作用于末尾操作数，再按一次还原（5 → −5 → 5；4 → (1÷4) → 4） */
bool calc_toggle(char *expr, size_t cap, int kind);
/* 算完结果后按：作用于整个算式（2+3 → −(2+3) → 2+3） */
bool calc_toggle_whole(char *expr, size_t cap, int kind);
#ifdef __cplusplus
}
#endif
