/* 计算器引擎（高一数学）：递归下降求值 + 精确形式识别（分数、根式 a√b/c、π 倍数）
 * 与原型 calc-engine.js 相比：数值用 double 计算，精确形式由结果反推（非符号运算），见 NOTES。 */
#include "kobi_calc.h"
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>

typedef struct { const char *s; bool deg; double ans; bool err; } P;
static double expr(P *p);
static void ws(P *p) { while (*p->s == ' ') p->s++; }
static bool eat(P *p, const char *t) { ws(p); size_t n = strlen(t); if (!strncmp(p->s, t, n)) { p->s += n; return true; } return false; }
static double torad(P *p, double x) { return p->deg ? x * M_PI / 180.0 : x; }
static double fromrad(P *p, double x) { return p->deg ? x * 180.0 / M_PI : x; }
static double snap(double v) { double r = round(v); return fabs(v - r) < 1e-12 ? r : v; }
static double trig_fix(double v) { return fabs(v) < 1e-13 ? 0 : snap(v); }

static double primary(P *p)
{
    ws(p);
    if (eat(p, "(")) { double v = expr(p); if (!eat(p, ")")) { /* 允许未闭合括号 */ } return v; }
    if (eat(p, "|")) { double v = expr(p); eat(p, "|"); return fabs(v); }
    if (eat(p, "π")) return M_PI;
    if (eat(p, "Ans")) return p->ans;
    static const char *fn[] = {"sin⁻¹", "cos⁻¹", "tan⁻¹", "sin", "cos", "tan", "lg", "ln", "√", "log", "root", NULL};
    for (int i = 0; fn[i]; i++) {
        if (!eat(p, fn[i])) continue;
        bool paren = eat(p, "(");
        double a = paren ? expr(p) : primary(p), b = 0;
        if ((i == 9 || i == 10)) { if (eat(p, ",")) b = expr(p); else { p->err = true; return NAN; } }
        if (paren) eat(p, ")");
        switch (i) {
        case 0: if (a < -1 || a > 1) p->err = true; return fromrad(p, asin(a));
        case 1: if (a < -1 || a > 1) p->err = true; return fromrad(p, acos(a));
        case 2: return fromrad(p, atan(a));
        case 3: return trig_fix(sin(torad(p, a)));
        case 4: return trig_fix(cos(torad(p, a)));
        case 5: { double c = cos(torad(p, a)); if (fabs(c) < 1e-13) { p->err = true; return NAN; } return trig_fix(tan(torad(p, a))); }
        case 6: if (a <= 0) p->err = true; return snap(log10(a));
        case 7: if (a <= 0) p->err = true; return snap(log(a));
        case 8: if (a < 0) p->err = true; return snap(sqrt(a));
        case 9: if (a <= 0 || a == 1 || b <= 0) p->err = true; return snap(log(b) / log(a));      /* log(a,b) = logₐb */
        case 10: { if (a == 0) { p->err = true; return NAN; } double r = b < 0 && fmod(a, 2) == 1 ? -pow(-b, 1 / a) : pow(b, 1 / a); if (b < 0 && fmod(a, 2) != 1) p->err = true; return snap(r); }
        }
    }
    if (*p->s == 'e' && strncmp(p->s, "e^", 2) && 1) { p->s++; return M_E; }
    if (eat(p, "e^")) { double v = primary(p); return snap(exp(v)); }
    if (isdigit((unsigned char)*p->s) || *p->s == '.') {
        char *end; double v = strtod(p->s, &end);
        if (end == p->s) { p->err = true; return NAN; }
        p->s = end; return v;
    }
    p->err = true;
    return NAN;
}
static double postfix(P *p)
{
    double v = primary(p);
    for (;;) {
        if (eat(p, "²")) v = v * v;
        else if (eat(p, "^")) { double e = 0; ws(p); if (eat(p, "(")) { e = expr(p); eat(p, ")"); } else e = primary(p);
            if (v < 0 && e != floor(e)) { double q = 1 / e; if (fabs(q - round(q)) < 1e-9 && ((long)round(q)) % 2) v = -pow(-v, e); else p->err = true; } else v = pow(v, e); v = snap(v); }
        else if (eat(p, "%")) v /= 100;
        else break;
    }
    return v;
}
static double unary(P *p)
{
    ws(p);
    if (eat(p, "−") || eat(p, "-")) return -unary(p);
    if (eat(p, "+")) return unary(p);
    return postfix(p);
}
static double term(P *p)
{
    double v = unary(p);
    for (;;) {
        ws(p);
        if (eat(p, "×") || eat(p, "*")) v *= unary(p);
        else if (eat(p, "÷") || eat(p, "/")) { double d = unary(p); if (d == 0) p->err = true; v /= d; }
        else if (*p->s && (*p->s == '(' || !strncmp(p->s, "π", 2) || !strncmp(p->s, "√", 3) || !strncmp(p->s, "sin", 3) || !strncmp(p->s, "cos", 3) || !strncmp(p->s, "tan", 3) || !strncmp(p->s, "ln", 2) || !strncmp(p->s, "lg", 2)))
            v *= unary(p);   /* 隐式乘法：2π、3√2、2(1+1) */
        else break;
    }
    return v;
}
static double expr(P *p)
{
    double v = term(p);
    for (;;) {
        if (eat(p, "+")) v += term(p);
        else if (eat(p, "−") || eat(p, "-")) v -= term(p);
        else break;
    }
    return v;
}

bool calc_eval(const char *s, bool deg, double ans, double *out)
{
    P p = {s, deg, ans, false};
    double v = expr(&p);
    ws(&p);
    if (*p.s && strcmp(p.s, ")")) { while (*p.s == ')') p.s++; if (*p.s) p.err = true; }
    if (p.err || isnan(v) || isinf(v)) return false;
    *out = snap(v);
    return true;
}

/* 有理逼近（连分数，分母 ≤ maxd） */
static bool rat(double x, long maxd, long *n, long *d)
{
    double a = fabs(x); long h0 = 0, h1 = 1, k0 = 1, k1 = 0; double r = a;
    for (int i = 0; i < 30; i++) {
        long ai = (long)floor(r);
        long h2 = ai * h1 + h0, k2 = ai * k1 + k0;
        if (k2 > maxd) break;
        h0 = h1; h1 = h2; k0 = k1; k1 = k2;
        if (fabs((double)h1 / k1 - a) < 1e-10 * (1 + a)) { *n = x < 0 ? -h1 : h1; *d = k1; return true; }
        double f = r - ai; if (f < 1e-15) break; r = 1 / f;
    }
    return false;
}
static void fmt_dec(double v, char *o, size_t c)
{
    if (fabs(v) >= 1e12 || (fabs(v) < 1e-6 && v != 0)) { snprintf(o, c, "%.6g", v); return; }
    snprintf(o, c, "%.10f", v);
    char *e = o + strlen(o) - 1;
    while (e > o && *e == '0') *e-- = 0;
    if (*e == '.') *e = 0;
    if (!strcmp(o, "-0")) strcpy(o, "0");
    for (char *q = o; *q; q++) if (*q == '-') { memmove(q + 3, q + 1, strlen(q + 1) + 1); memcpy(q, "−", 3); break; }
}
void calc_format(double v, bool prefer_dec, char *exact, size_t ce, char *dec, size_t cd)
{
    fmt_dec(v, dec, cd);
    exact[0] = 0;
    if (prefer_dec) return;
    long n, d;
    const char *neg = v < 0 ? "−" : "";
    if (v == round(v) && fabs(v) < 1e12) return;            /* 整数：不需要精确形式 */
    if (rat(v, 1000, &n, &d)) { snprintf(exact, ce, "%s%ld/%ld", neg, labs(n), d); return; }
    /* π 倍数 */
    if (rat(v / M_PI, 100, &n, &d)) {
        char co[24] = "";
        if (labs(n) != 1) snprintf(co, sizeof co, "%ld", labs(n));
        if (d == 1) snprintf(exact, ce, "%s%sπ", neg, co);
        else snprintf(exact, ce, "%s%sπ/%ld", neg, co, d);
        return;
    }
    /* 根式：v = (a/c)√b，b 无平方因子 */
    double v2 = v * v;
    for (long b = 2; b <= 300; b++) {
        bool sqfree = true; for (long q = 2; q * q <= b; q++) if (b % (q * q) == 0) { sqfree = false; break; }
        if (!sqfree) continue;
        double k = fabs(v) / sqrt((double)b);
        if (rat(k, 200, &n, &d)) {
            char co[24] = "";
            if (n != 1) snprintf(co, sizeof co, "%ld", n);
            if (d == 1) snprintf(exact, ce, "%s%s√%ld", neg, co, b);
            else snprintf(exact, ce, "%s%s√%ld/%ld", neg, co, b, d);
            return;
        }
    }
    (void)v2;
}

int calc_quadratic(double a, double b, double c, calc_quad_t *q)
{
    memset(q, 0, sizeof *q);
    if (a == 0) return -1;
    double D = b * b - 4 * a * c;
    q->delta = D; q->vx = -b / (2 * a); q->vy = c - b * b / (4 * a);
    if (D < -1e-12) { q->n = 0; return 0; }
    if (fabs(D) <= 1e-12) { q->n = 1; q->x1 = q->x2 = -b / (2 * a); return 1; }
    double s = sqrt(D);
    q->x1 = (-b - s) / (2 * a); q->x2 = (-b + s) / (2 * a);
    if (q->x1 > q->x2) { double t = q->x1; q->x1 = q->x2; q->x2 = t; }
    q->n = 2;
    return 2;
}
