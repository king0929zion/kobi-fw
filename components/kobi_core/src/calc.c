/* 计算器引擎（高一数学，人教 A 版必修一、二）：移植原型 calc-engine.js 的符号精确运算。
 * 数值 = {v: 浮点, x: 精确形式|无}；精确形式是至多 4 项之和，项 = 有理数 × ⁿ√m × π^p × e^q。
 * 有理数用 int64（中间量 __int128），超出 1e15 时精确形式作废，只保留小数（与原型 LIM 相同）。
 * 定义域错误（除零、负数开偶次方、tan 90° 等）→ 返回 false，界面只显示「错误」。 */
#include "kobi_calc.h"
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>

/* 32 位 RISC-V 没有 __int128：中间量用 int64 + 溢出检查（__builtin_*_overflow），乘法前先约分 */
static bool mul64(int64_t a, int64_t b, int64_t *r) { return !__builtin_mul_overflow(a, b, r); }
static bool add64(int64_t a, int64_t b, int64_t *r) { return !__builtin_add_overflow(a, b, r); }
static int64_t gcd64(int64_t a, int64_t b);
#define LIM 1000000000000000LL   /* 1e15 */
typedef struct { int64_t p, q; } rq_t;
typedef struct { rq_t c; int n; int64_t m; int pi, e; } tm_t;
typedef struct { bool ok; int nt; tm_t t[CALC_MAXT]; } ex_t;     /* ok=false 表示无精确形式 */

static bool g_err;     /* 数学错误（单线程 UI 调用） */
static void fail(void) { g_err = true; }

int64_t gcd64_(void);
static int64_t gcd64(int64_t a, int64_t b) { if (a < 0) a = -a; if (b < 0) b = -b; while (b) { int64_t t = a % b; a = b; b = t; } return a; }
static bool Q(int64_t p, int64_t q, rq_t *o)
{
    if (q == 0) { fail(); return false; }
    if (q < 0) { if (p == INT64_MIN || q == INT64_MIN) return false; p = -p; q = -q; }
    int64_t a = p < 0 ? -p : p, b = q;
    while (b) { int64_t t = a % b; a = b; b = t; }
    if (a == 0) a = 1;
    p /= a; q /= a;
    if (p > LIM || p < -LIM || q > LIM) return false;
    o->p = (int64_t)p; o->q = (int64_t)q;
    return true;
}
static bool qadd(rq_t a, rq_t b, rq_t *o)
{
    int64_t g = gcd64(a.q, b.q), l, x, y, p;
    if (!mul64(a.q / g, b.q, &l) || !mul64(a.p, l / a.q, &x) || !mul64(b.p, l / b.q, &y) || !add64(x, y, &p)) return false;
    return Q(p, l, o);
}
static bool qmul(rq_t a, rq_t b, rq_t *o)
{
    int64_t g1 = gcd64(a.p, b.q), g2 = gcd64(b.p, a.q), p, q;
    if (!g1) g1 = 1;
    if (!g2) g2 = 1;
    if (!mul64(a.p / g1, b.p / g2, &p) || !mul64(a.q / g2, b.q / g1, &q)) return false;
    return Q(p, q, o);
}
static bool qinv(rq_t a, rq_t *o) { if (a.p == 0) { fail(); return false; } return Q(a.q, a.p, o); }
static double qf(rq_t a) { return (double)a.p / (double)a.q; }
static rq_t RQ(int64_t p, int64_t q) { rq_t r = {0, 1}; Q(p, q, &r); return r; }

/* 整数幂，超过 lim 返回 -1 */
static int64_t ipow(int64_t b, int e, int64_t lim)
{
    int64_t r = 1;
    for (int i = 0; i < e; i++) { if (!mul64(r, b, &r) || r > lim || r < -lim) return -1; }
    return r;
}
/* ⁿ√m → k·ᵈ√m'（m ≤ 1e12） */
static bool simprad(int n, int64_t m, int64_t *k, int *no, int64_t *mo)
{
    if (m == 1 || n == 1) { *k = m == 1 ? 1 : m; *no = 1; *mo = 1; return true; }
    if (m > 1000000000000LL || m < 1) return false;
    int64_t fp[16]; int fe[16], nf = 0; int64_t x = m;
    for (int64_t d = 2; d * d <= x && d < 1000000; d += d == 2 ? 1 : 2) {
        if (x % d) continue;
        int e = 0; while (x % d == 0) { x /= d; e++; }
        fp[nf] = d; fe[nf] = e; nf++;
    }
    if (x > 1) { fp[nf] = x; fe[nf] = 1; nf++; }
    int64_t kk = 1; int64_t rp[16]; int re[16], nr = 0;
    for (int i = 0; i < nf; i++) {
        for (int j = 0; j < fe[i] / n; j++) { if (!mul64(kk, fp[i], &kk) || kk > LIM) return false; }
        if (fe[i] % n) { rp[nr] = fp[i]; re[nr] = fe[i] % n; nr++; }
    }
    if (!nr) { *k = (int64_t)kk; *no = 1; *mo = 1; return true; }
    int g = n;
    for (int i = 0; i < nr; i++) { int a = g, b = re[i]; while (b) { int t = a % b; a = b; b = t; } g = a; }
    int64_t mm = 1;
    for (int i = 0; i < nr; i++) for (int j = 0; j < re[i] / g; j++) { if (!mul64(mm, rp[i], &mm) || mm > LIM) return false; }
    *k = (int64_t)kk; *no = n / g; *mo = (int64_t)mm;
    return true;
}

static int tcmp(const tm_t *a, const tm_t *b)
{
    if (a->n != b->n) return a->n - b->n;
    if (a->m != b->m) return a->m < b->m ? -1 : 1;
    if (a->pi != b->pi) return a->pi - b->pi;
    return a->e - b->e;
}
static bool samekey(const tm_t *a, const tm_t *b) { return a->n == b->n && a->m == b->m && a->pi == b->pi && a->e == b->e; }
/* 合并同类项；超过 4 项视为无精确形式 */
static ex_t norm(const tm_t *in, int n)
{
    ex_t r; memset(&r, 0, sizeof r); r.ok = true;
    tm_t tmp[CALC_MAXT * CALC_MAXT]; int k = 0;
    for (int i = 0; i < n; i++) {
        if (in[i].c.p == 0) continue;
        int j; for (j = 0; j < k; j++) if (samekey(&tmp[j], &in[i])) break;
        if (j < k) { if (!qadd(tmp[j].c, in[i].c, &tmp[j].c)) { r.ok = false; return r; } }
        else tmp[k++] = in[i];
    }
    int m = 0;
    for (int i = 0; i < k; i++) if (tmp[i].c.p) tmp[m++] = tmp[i];
    if (m > CALC_MAXT) { r.ok = false; return r; }
    for (int i = 1; i < m; i++) for (int j = i; j > 0 && tcmp(&tmp[j], &tmp[j - 1]) < 0; j--) { tm_t t = tmp[j]; tmp[j] = tmp[j - 1]; tmp[j - 1] = t; }
    memcpy(r.t, tmp, sizeof(tm_t) * m); r.nt = m;
    return r;
}
static ex_t NONE(void) { ex_t r; memset(&r, 0, sizeof r); return r; }
static ex_t XR(rq_t q) { ex_t r; memset(&r, 0, sizeof r); r.ok = true; if (q.p) { r.t[0].c = q; r.t[0].n = 1; r.t[0].m = 1; r.nt = 1; } return r; }
static ex_t XT(rq_t c, int n, int64_t m, int pi, int e) { ex_t r; memset(&r, 0, sizeof r); r.ok = true; r.t[0] = (tm_t){c, n, m, pi, e}; r.nt = 1; return r; }
static bool tmul(const tm_t *a, const tm_t *b, tm_t *o)
{
    rq_t c; if (!qmul(a->c, b->c, &c)) return false;
    int n; int64_t m;
    if (a->n == 1) { n = b->n; m = b->m; }
    else if (b->n == 1) { n = a->n; m = a->m; }
    else {
        int g = a->n, h = b->n; while (h) { int t = g % h; g = h; h = t; }
        int N = a->n * b->n / g; if (N > 12) return false;
        int64_t x = ipow(a->m, N / a->n, 1000000000000LL), y = ipow(b->m, N / b->n, 1000000000000LL);
        if (x < 0 || y < 0 || !mul64(x, y, &m) || m > 1000000000000LL) return false;
        n = N;
    }
    int64_t k; int no; int64_t mo;
    if (!simprad(n, m, &k, &no, &mo)) return false;
    if (!qmul(c, RQ(k, 1), &c)) return false;
    *o = (tm_t){c, no, mo, a->pi + b->pi, a->e + b->e};
    return true;
}
static ex_t xadd(ex_t a, ex_t b)
{
    if (!a.ok || !b.ok) return NONE();
    tm_t t[2 * CALC_MAXT]; memcpy(t, a.t, sizeof(tm_t) * a.nt); memcpy(t + a.nt, b.t, sizeof(tm_t) * b.nt);
    return norm(t, a.nt + b.nt);
}
static ex_t xneg(ex_t a) { for (int i = 0; i < a.nt; i++) a.t[i].c.p = -a.t[i].c.p; return a; }
static ex_t xmul(ex_t a, ex_t b)
{
    if (!a.ok || !b.ok) return NONE();
    tm_t t[CALC_MAXT * CALC_MAXT]; int k = 0;
    for (int i = 0; i < a.nt; i++) for (int j = 0; j < b.nt; j++) if (!tmul(&a.t[i], &b.t[j], &t[k++])) return NONE();
    return norm(t, k);
}
static bool tinv(const tm_t *t, tm_t *o)
{
    if (t->c.p == 0) { fail(); return false; }
    rq_t c; if (!qinv(t->c, &c)) return false;
    if (t->n == 1) { *o = (tm_t){c, 1, 1, -t->pi, -t->e}; return true; }
    int64_t mm = ipow(t->m, t->n - 1, 1000000000000LL); if (mm < 0) return false;
    int64_t k; int no; int64_t mo;
    if (!simprad(t->n, mm, &k, &no, &mo)) return false;
    if (!qmul(c, RQ(k, t->m), &c)) return false;
    *o = (tm_t){c, no, mo, -t->pi, -t->e};
    return true;
}
static ex_t xinv(ex_t a)
{
    if (!a.ok) return NONE();
    if (!a.nt) { fail(); return NONE(); }
    if (a.nt == 1) { ex_t r = a; if (!tinv(&a.t[0], &r.t[0])) return NONE(); return r; }
    if (a.nt == 2) {   /* 共轭有理化 (x+y)⁻¹=(x−y)/(x²−y²) */
        ex_t x = a, y = a; x.nt = 1; y.t[0] = a.t[1]; y.nt = 1;
        ex_t d = xadd(xmul(x, x), xneg(xmul(y, y)));
        if (d.ok && d.nt == 1) return xmul(xadd(x, xneg(y)), xinv(d));
    }
    return NONE();
}
static bool israt(const ex_t *a) { return a->ok && (a->nt == 0 || (a->nt == 1 && a->t[0].n == 1 && !a->t[0].pi && !a->t[0].e)); }
static rq_t ratv(const ex_t *a) { return a->nt ? a->t[0].c : (rq_t){0, 1}; }
static double tof(const ex_t *a)
{
    double s = 0;
    for (int i = 0; i < a->nt; i++) { const tm_t *t = &a->t[i]; s += qf(t->c) * (t->n == 1 ? 1 : pow((double)t->m, 1.0 / t->n)) * pow(M_PI, t->pi) * pow(M_E, t->e); }
    return s;
}
static ex_t ONE(void) { return XR(RQ(1, 1)); }
static ex_t xpow(ex_t a, ex_t b)
{
    if (!a.ok || !israt(&b)) return NONE();
    rq_t e = ratv(&b); int64_t p = e.p, q = e.q;
    if (q == 1) {
        if (llabs(p) > 64) return NONE();
        if (p == 0) { if (!a.nt) fail(); return ONE(); }
        ex_t base = p < 0 ? xinv(a) : a; if (!base.ok) return NONE();
        if (a.nt > 1 && llabs(p) > 8) return NONE();
        ex_t r = ONE();
        for (int64_t i = 0; i < llabs(p); i++) { r = xmul(r, base); if (!r.ok) return NONE(); }
        return r;
    }
    if (q > 12 || llabs(p) > 24) return NONE();
    if (!a.nt) { if (p < 0) fail(); return XR(RQ(0, 1)); }
    if (a.nt != 1) return NONE();
    tm_t t = a.t[0]; if (t.pi || t.e) return NONE();
    rq_t c = t.c; int64_t sign = 1;
    if (c.p < 0) { if (q % 2 == 0) { fail(); return NONE(); } sign = -1; c.p = -c.p; }
    int64_t N = t.n * q; if (N > 12) return NONE();
    int64_t num = ipow(c.p, t.n, LIM), den = ipow(c.q, t.n, LIM);
    if (num < 0 || den < 0 || !mul64(num, t.m, &num) || num > LIM) return NONE();
    int64_t P = p; if (P < 0) { int64_t s = num; num = den; den = s; P = -P; }
    num = ipow(num, (int)P, LIM); den = ipow(den, (int)P, LIM);
    if (num < 0 || den < 0) return NONE();
    int64_t dd = ipow(den, (int)N - 1, LIM), nd;
    if (dd < 0 || !mul64(num, dd, &nd) || nd > 1000000000000LL) return NONE();
    int64_t k; int no; int64_t mo;
    if (!simprad((int)N, nd, &k, &no, &mo)) return NONE();
    rq_t cc; if (!Q(sign * k, den, &cc)) return NONE();
    return XT(cc, no, mo, 0, 0);
}
static bool xeq(ex_t a, ex_t b) { ex_t d = xadd(a, xneg(b)); return d.ok && d.nt == 0; }

/* ---------- 特殊角：sin(15°·k) ---------- */
static ex_t sinK(int k)
{
    k = ((k % 24) + 24) % 24; int s = k >= 12 ? -1 : 1; k %= 12; int j = k <= 6 ? k : 12 - k;
    ex_t v;
    switch (j) {
    case 0: v = XR(RQ(0, 1)); break;
    case 1: { tm_t t[2] = {{RQ(1, 4), 2, 6, 0, 0}, {RQ(-1, 4), 2, 2, 0, 0}}; v = norm(t, 2); break; }
    case 2: v = XR(RQ(1, 2)); break;
    case 3: v = XT(RQ(1, 2), 2, 2, 0, 0); break;
    case 4: v = XT(RQ(1, 2), 2, 3, 0, 0); break;
    case 5: { tm_t t[2] = {{RQ(1, 4), 2, 6, 0, 0}, {RQ(1, 4), 2, 2, 0, 0}}; v = norm(t, 2); break; }
    default: v = ONE(); break;
    }
    return s < 0 ? xneg(v) : v;
}
static ex_t cosK(int k) { return sinK(k + 6); }
static bool angK(const ex_t *a, bool deg, int *k)
{
    if (!a->ok) return false;
    if (a->nt == 0) { *k = 0; return true; }
    if (a->nt != 1) return false;
    const tm_t *t = &a->t[0]; if (t->n != 1 || t->e) return false;
    rq_t d;
    if (deg) { if (t->pi) return false; d = t->c; }
    else { if (t->pi != 1) return false; if (!qmul(t->c, RQ(180, 1), &d)) return false; }
    int64_t q15; rq_t kk; if (!mul64(d.q, 15, &q15) || !Q(d.p, q15, &kk) || kk.q != 1) return false;
    *k = (int)kk.p; return true;
}

/* ---------- 值 ---------- */
static calc_val_t V(double v, ex_t x)
{
    calc_val_t r; memset(&r, 0, sizeof r);
    if (!isfinite(v)) { fail(); return r; }
    if (x.ok) { double f = tof(&x); if (isfinite(f)) v = f; }
    r.v = v; r.has_x = x.ok; r.nt = x.nt;
    for (int i = 0; i < x.nt; i++) { r.t[i].p = x.t[i].c.p; r.t[i].q = x.t[i].c.q; r.t[i].n = x.t[i].n; r.t[i].m = x.t[i].m; r.t[i].pi = x.t[i].pi; r.t[i].e = x.t[i].e; }
    return r;
}
static ex_t EX(const calc_val_t *v)
{
    ex_t r; memset(&r, 0, sizeof r);
    r.ok = v->has_x; r.nt = v->nt;
    for (int i = 0; i < v->nt; i++) r.t[i] = (tm_t){{v->t[i].p, v->t[i].q}, v->t[i].n, v->t[i].m, v->t[i].pi, v->t[i].e};
    return r;
}
static calc_val_t VX(ex_t x) { return V(tof(&x), x); }
static double R2(double v) { return round(v * 1e13) / 1e13; }
static calc_val_t o_add(calc_val_t a, calc_val_t b) { return V(a.v + b.v, xadd(EX(&a), EX(&b))); }
static calc_val_t o_sub(calc_val_t a, calc_val_t b) { return V(a.v - b.v, xadd(EX(&a), xneg(EX(&b)))); }
static calc_val_t o_mul(calc_val_t a, calc_val_t b) { return V(a.v * b.v, xmul(EX(&a), EX(&b))); }
static calc_val_t o_div(calc_val_t a, calc_val_t b)
{
    if (b.v == 0 || (b.has_x && !b.nt)) { fail(); return a; }
    return V(a.v / b.v, xmul(EX(&a), xinv(EX(&b))));
}
static calc_val_t o_neg(calc_val_t a) { return V(-a.v, xneg(EX(&a))); }
static calc_val_t o_pow(calc_val_t a, calc_val_t b)
{
    if (a.v == 0 && b.v <= 0) { fail(); return a; }
    if (a.v < 0 && b.v != floor(b.v)) {   /* 负数的奇数次方根 */
        ex_t x = xpow(EX(&a), EX(&b)); if (x.ok && !g_err) return VX(x);
        fail(); return a;
    }
    double r = pow(a.v, b.v); if (!isfinite(r)) { fail(); return a; }
    return V(r, xpow(EX(&a), EX(&b)));
}
static calc_val_t o_sqrt(calc_val_t a) { if (a.v < 0) { fail(); return a; } return V(sqrt(a.v), xpow(EX(&a), XR(RQ(1, 2)))); }
static calc_val_t o_root(calc_val_t n, calc_val_t a)
{
    if (n.v != floor(n.v) || n.v < 2) { fail(); return a; }
    if (a.v < 0 && fmod(n.v, 2) == 0) { fail(); return a; }
    double f = a.v < 0 ? -pow(-a.v, 1 / n.v) : pow(a.v, 1 / n.v);
    ex_t nx = EX(&n);
    return V(f, israt(&nx) ? xpow(EX(&a), XR(RQ(1, ratv(&nx).p))) : NONE());
}
static calc_val_t o_abs(calc_val_t a) { return a.v < 0 ? o_neg(a) : a; }
static calc_val_t o_pct(calc_val_t a) { return V(a.v / 100, xmul(EX(&a), XR(RQ(1, 100)))); }
static calc_val_t o_log(calc_val_t b, calc_val_t a)
{
    if (a.v <= 0 || b.v <= 0 || b.v == 1) { fail(); return a; }
    double f = log(a.v) / log(b.v);
    ex_t x = NONE();
    if (a.has_x && b.has_x) for (int q = 1; q <= 12 && !x.ok; q++) {
        double pq = f * q; long p = lround(pq);
        if (fabs(pq - p) < 1e-9 && labs(p) <= 200) {
            ex_t e = XR(RQ(p, q)); bool save = g_err; ex_t t = xpow(EX(&b), e); g_err = save;
            if (t.ok && xeq(t, EX(&a))) x = e;
        }
    }
    return V(x.ok ? tof(&x) : f, x);
}
static calc_val_t o_ln(calc_val_t a)
{
    if (a.v <= 0) { fail(); return a; }
    ex_t x = NONE();
    if (a.has_x && a.nt == 1) { const calc_term_t *t = &a.t[0]; if (t->n == 1 && !t->pi && t->p == 1 && t->q == 1) x = XR(RQ(t->e, 1)); }
    return V(x.ok ? tof(&x) : log(a.v), x);
}
static calc_val_t o_exp(calc_val_t a)
{
    ex_t ax = EX(&a), x = NONE();
    if (israt(&ax) && ratv(&ax).q == 1 && llabs(ratv(&ax).p) <= 12) x = XT(RQ(1, 1), 1, 1, 0, (int)ratv(&ax).p);
    double r = exp(a.v); if (!isfinite(r)) { fail(); return a; }
    return V(r, x);
}
static calc_val_t o_trig(int f, calc_val_t a, bool deg)   /* f: 0 sin 1 cos 2 tan */
{
    int k; ex_t ax = EX(&a); bool hk = angK(&ax, deg, &k);
    double r = deg ? a.v * M_PI / 180 : a.v;
    if (f == 2) {
        if (hk) {
            if (((k % 12) + 12) % 12 == 6) { fail(); return a; }
            ex_t x = xmul(sinK(k), xinv(cosK(k))); if (x.ok) return VX(x);
        }
        double c = cos(r); if (fabs(c) < 1e-13) { fail(); return a; }
        return V(R2(tan(r)), NONE());
    }
    if (hk) return VX(f == 0 ? sinK(k) : cosK(k));
    return V(R2(f == 0 ? sin(r) : cos(r)), NONE());
}
static calc_val_t o_atrig(int f, calc_val_t a, bool deg)
{
    double r;
    if (f < 2) { if (a.v < -1 - 1e-12 || a.v > 1 + 1e-12) { fail(); return a; } double v = a.v < -1 ? -1 : a.v > 1 ? 1 : a.v; r = f == 0 ? asin(v) : acos(v); }
    else r = atan(a.v);
    ex_t x = NONE();
    if (a.has_x) {
        double kd = r * 12 / M_PI; long k = lround(kd);
        if (fabs(kd - k) < 1e-9) {
            ex_t chk = f == 0 ? sinK((int)k) : f == 1 ? cosK((int)k) : (((k % 12) + 12) % 12 == 6 ? NONE() : xmul(sinK((int)k), xinv(cosK((int)k))));
            if (chk.ok && xeq(chk, EX(&a))) x = deg ? XR(RQ(15 * k, 1)) : XT(RQ(k, 12), 1, 1, 1, 0);
        }
    }
    return x.ok ? VX(x) : V(deg ? r * 180 / M_PI : r, NONE());
}

/* ---------- 解析（与 r1 语法相同：sin( √ |x| e^ ² % 隐式乘法 未闭合括号） ---------- */
typedef struct { const char *s; bool deg; const calc_val_t *ans; int depth; } P;
#define CALC_MAX_DEPTH 12   /* r4.3.2：括号 / 函数嵌套上限（每层解析约 5.5 KB 栈，见 calc_set_runner） */
static bool dive(P *p) { if (++p->depth > CALC_MAX_DEPTH) { fail(); return false; } return true; }
static calc_val_t expr(P *p);
static void ws(P *p) { while (*p->s == ' ') p->s++; }
static bool eat(P *p, const char *t) { ws(p); size_t n = strlen(t); if (!strncmp(p->s, t, n)) { p->s += n; return true; } return false; }
static calc_val_t num(double v, ex_t x) { return V(v, x); }
static calc_val_t primary(P *p);
static calc_val_t unary(P *p);
static calc_val_t postfix(P *p);
static calc_val_t primary(P *p)
{
    ws(p);
    calc_val_t z = num(0, XR(RQ(0, 1)));
    if (g_err) return z;
    if (eat(p, "(")) { if (!dive(p)) return z; calc_val_t v = expr(p); p->depth--; eat(p, ")"); return v; }
    if (eat(p, "|")) { if (!dive(p)) return z; calc_val_t v = expr(p); p->depth--; eat(p, "|"); return o_abs(v); }
    if (eat(p, "π")) return num(M_PI, XT(RQ(1, 1), 1, 1, 1, 0));
    if (eat(p, "Ans")) return p->ans ? *p->ans : z;
    static const char *fn[] = {"sin⁻¹", "cos⁻¹", "tan⁻¹", "sin", "cos", "tan", "lg", "ln", "√", "log", "root", "abs", NULL};
    for (int i = 0; fn[i]; i++) {
        if (!eat(p, fn[i])) continue;
        bool paren = eat(p, "(");
        if (!dive(p)) return z;
        calc_val_t a = paren ? expr(p) : postfix(p), b = z;
        if (i == 9 || i == 10) { if (eat(p, ",")) b = expr(p); else { p->depth--; fail(); return z; } }
        p->depth--;
        if (paren) eat(p, ")");
        if (g_err) return z;
        switch (i) {
        case 0: case 1: case 2: return o_atrig(i, a, p->deg);
        case 3: case 4: case 5: return o_trig(i - 3, a, p->deg);
        case 6: return o_log(num(10, XR(RQ(10, 1))), a);
        case 7: return o_ln(a);
        case 8: return o_sqrt(a);
        case 9: return o_log(a, b);          /* log(a,b) = logₐb */
        case 10: return o_root(a, b);        /* root(n,x) = ⁿ√x */
        default: return o_abs(a);
        }
    }
    if (eat(p, "e^")) { ws(p); if (!dive(p)) return z; calc_val_t v = eat(p, "(") ? expr(p) : primary(p); p->depth--; if (*p->s == ')') p->s++; return o_exp(v); }
    if (*p->s == 'e') { p->s++; return num(M_E, XT(RQ(1, 1), 1, 1, 0, 1)); }
    if (isdigit((unsigned char)*p->s) || *p->s == '.') {
        const char *st = p->s; int dots = 0;
        while (isdigit((unsigned char)*p->s) || *p->s == '.') { if (*p->s == '.') dots++; p->s++; }
        if (dots > 1 || (p->s - st == 1 && *st == '.')) { fail(); return z; }
        /* 精确有理数 */
        char buf[40]; int n = (int)(p->s - st); if (n > 38) n = 38; memcpy(buf, st, n); buf[n] = 0;
        double v = strtod(buf, NULL);
        int64_t ip = 0, den = 1; bool after = false, over = false;
        for (int i = 0; i < n && !over; i++) {
            if (buf[i] == '.') { after = true; continue; }
            if (!mul64(ip, 10, &ip) || !add64(ip, buf[i] - '0', &ip)) over = true;
            if (after && !mul64(den, 10, &den)) over = true;
            if (ip > LIM * 10 || den > LIM) over = true;
        }
        rq_t q;
        ex_t x = !over && Q(ip, den, &q) ? XR(q) : NONE();
        return num(v, x);
    }
    fail();
    return z;
}
static calc_val_t postfix(P *p)
{
    calc_val_t v = primary(p);
    for (;;) {
        if (g_err) return v;
        if (eat(p, "²")) v = o_pow(v, num(2, XR(RQ(2, 1))));
        else if (eat(p, "^")) { ws(p); if (!dive(p)) return v; calc_val_t e; if (eat(p, "(")) { e = expr(p); eat(p, ")"); } else e = unary(p); p->depth--; v = o_pow(v, e); }
        else if (eat(p, "%")) v = o_pct(v);
        else break;
    }
    return v;
}
static calc_val_t unary(P *p)
{
    ws(p);
    if (eat(p, "−") || eat(p, "-")) { if (!dive(p)) { calc_val_t z = {0}; return z; } calc_val_t v = o_neg(unary(p)); p->depth--; return v; }
    if (eat(p, "+")) { if (!dive(p)) { calc_val_t z = {0}; return z; } calc_val_t v = unary(p); p->depth--; return v; }
    return postfix(p);
}
static bool atom_start(const char *s)
{
    return *s && (*s == '(' || isdigit((unsigned char)*s) || *s == '.' || !strncmp(s, "π", 2) || !strncmp(s, "√", 3) || !strncmp(s, "sin", 3) || !strncmp(s, "cos", 3) || !strncmp(s, "tan", 3) ||
                  !strncmp(s, "ln", 2) || !strncmp(s, "lg", 2) || !strncmp(s, "log", 3) || !strncmp(s, "root", 4) || !strncmp(s, "abs", 3) || !strncmp(s, "Ans", 3) || *s == 'e');
}
static calc_val_t term(P *p)
{
    calc_val_t v = unary(p);
    for (;;) {
        if (g_err) return v;
        ws(p);
        if (eat(p, "×") || eat(p, "*")) v = o_mul(v, unary(p));
        else if (eat(p, "÷") || eat(p, "/")) v = o_div(v, unary(p));
        else if (atom_start(p->s)) v = o_mul(v, unary(p));   /* 隐式乘法：2π、3√2、2(1+1) */
        else break;
    }
    return v;
}
static calc_val_t expr(P *p)
{
    calc_val_t v = term(p);
    for (;;) {
        if (g_err) return v;
        if (eat(p, "+")) v = o_add(v, term(p));
        else if (eat(p, "−") || eat(p, "-")) v = o_sub(v, term(p));
        else break;
    }
    return v;
}

/* r4.3.2：计算器进入即闪退的根因 —— 解析器是递归下降、每层按值传 calc_val_t（约 184 B），-O2 内联后
 * primary 5.2 KB、term 2.7 KB、expr 2.5 KB、postfix 2.2 KB、calc_quad_x 4.4 KB（riscv32-esp-elf-gcc -fstack-usage），
 * 一层括号就要 ~13 KB，而 LVGL 任务栈只有 10 KB；进页面时一元二次页就用默认系数 1,-3,2 求根 → 栈溢出。
 * 修法：① 对外入口经 calc_set_runner 交给宿主在大栈（设备：PSRAM 64 KB 栈的 calc 任务）上执行；
 * ② 嵌套深度上限 CALC_MAX_DEPTH；③ calc.c 以 -fno-inline 编译（CMakeLists），每层降到 ~5.5 KB。 */
static void (*s_runner)(void (*fn)(void *), void *arg);
void calc_set_runner(void (*run)(void (*fn)(void *), void *arg)) { s_runner = run; }
static void run_big(void (*fn)(void *), void *arg) { if (s_runner) s_runner(fn, arg); else fn(arg); }
static bool calc_eval_x_impl(const char *s, bool deg, const calc_val_t *ans, calc_val_t *out);
typedef struct { const char *s; bool deg; const calc_val_t *ans; calc_val_t *out; bool ok; } evj_t;
static void ev_job(void *a) { evj_t *j = (evj_t *)a; j->ok = calc_eval_x_impl(j->s, j->deg, j->ans, j->out); }
bool calc_eval_x(const char *s, bool deg, const calc_val_t *ans, calc_val_t *out)
{
    if (!s) return false;
    evj_t j = {s, deg, ans, out, false};
    run_big(ev_job, &j);
    return j.ok;
}
static bool calc_eval_x_impl(const char *s, bool deg, const calc_val_t *ans, calc_val_t *out)
{
    g_err = false;
    P p = {s, deg, ans, 0};
    calc_val_t v = expr(&p);
    ws(&p);
    while (*p.s == ')') { p.s++; ws(&p); }   /* 多余的右括号忽略 */
    if (*p.s) g_err = true;
    if (g_err || !isfinite(v.v)) return false;
    if (fabs(v.v) < 1e-15 && !v.has_x) v.v = 0;
    *out = v;
    return true;
}
bool calc_eval(const char *s, bool deg, double ans, double *out)
{
    calc_val_t a = V(ans, NONE()), r;
    g_err = false;
    if (!calc_eval_x(s, deg, &a, &r)) return false;
    *out = r.v;
    return true;
}

/* ---------- 显示 ---------- */
static void fmt_dec(double v, char *o, size_t c)
{
    double a = fabs(v);
    if (a < 1e-15) { snprintf(o, c, "0"); return; }
    if (a >= 1e12 || a < 1e-6) {
        char b[48]; snprintf(b, sizeof b, "%.8e", v);
        char *e = strchr(b, 'e'), mant[32], ex[16];
        size_t ml = (size_t)(e - b); memcpy(mant, b, ml); mant[ml] = 0;
        char *z = mant + ml - 1; while (z > mant && *z == '0') *z-- = 0; if (*z == '.') *z = 0;
        int ev = atoi(e + 1); snprintf(ex, sizeof ex, "e%d", ev);
        snprintf(o, c, "%s%s", mant, ex);
    } else {
        int mag = (int)floor(log10(a));
        int dec = 9 - mag; if (dec < 0) dec = 0; if (dec > 16) dec = 16;
        snprintf(o, c, "%.*f", dec, v);
        if (strchr(o, '.')) { char *z = o + strlen(o) - 1; while (*z == '0') *z-- = 0; if (*z == '.') *z = 0; }
        if (!strcmp(o, "-0")) snprintf(o, c, "0");
    }
    for (char *q = o; *q; q++) if (*q == '-') { memmove(q + 3, q + 1, strlen(q + 1) + 1); memcpy(q, "−", 3); q += 2; }
}
typedef struct { char *o; size_t n, cap; } sb_t;
static void sb(sb_t *b, const char *s) { size_t l = strlen(s); if (b->n + l + 1 > b->cap) { b->n = b->cap; return; } memcpy(b->o + b->n, s, l); b->n += l; b->o[b->n] = 0; }
static void sbi(sb_t *b, int64_t v) { char t[24]; snprintf(t, sizeof t, "%lld", (long long)v); sb(b, t); }
/* 一项的「系数绝对值 + 根式 + π^p + e^q」，返回是否为单个数字（用于判断是否要括号） */
static int factors(sb_t *b, const tm_t *t, int64_t cabs, int pi, int e)
{
    int nsym = (t->n != 1) + (pi > 0) + (e > 0), parts = 0;
    if (cabs != 1 || !nsym) { sbi(b, cabs); parts++; }
    if (t->n != 1) {
        if (t->n == 2) sb(b, "√"); else if (t->n == 3) sb(b, "∛"); else { sbi(b, t->n); sb(b, "√"); }
        sbi(b, t->m); parts++;
    }
    if (pi > 0) { sb(b, "π"); if (pi > 1) { sb(b, "^"); sbi(b, pi); } parts++; }
    if (e > 0) { sb(b, "e"); if (e > 1) { sb(b, "^"); sbi(b, e); } parts++; }
    return parts;
}
static void exact_text(const calc_val_t *v, char *out, size_t cap)
{
    sb_t b = {out, 0, cap}; out[0] = 0;
    ex_t x = EX(v);
    if (!x.nt) { sb(&b, "0"); return; }
    if (x.t[0].c.p < 0) {   /* 首项为负时把第一个正项提前 */
        for (int i = 1; i < x.nt; i++) if (x.t[i].c.p > 0) { tm_t t = x.t[i]; memmove(&x.t[1], &x.t[0], sizeof(tm_t) * i); x.t[0] = t; break; }
    }
    bool allpos = true; for (int i = 0; i < x.nt; i++) if (x.t[i].pi < 0 || x.t[i].e < 0) allpos = false;
    if (allpos) {
        int64_t D = 1;
        for (int i = 0; i < x.nt; i++) { int64_t g = gcd64(D, x.t[i].c.q); if (!mul64(D / g, x.t[i].c.q, &D) || D > LIM) { out[0] = 0; return; } }
        char num[96]; sb_t nb = {num, 0, sizeof num}; num[0] = 0;
        for (int i = 0; i < x.nt; i++) {
            int64_t c;
            if (!mul64(x.t[i].c.p, D / x.t[i].c.q, &c) || c > LIM || c < -LIM) { out[0] = 0; return; }
            if (i == 0) { if (c < 0 && D == 1) sb(&nb, "−"); }
            else sb(&nb, c < 0 ? "−" : "+");
            factors(&nb, &x.t[i], (int64_t)(c < 0 ? -c : c), x.t[i].pi, x.t[i].e);
        }
        if (D == 1) { sb(&b, num); return; }
        bool neg1 = x.nt == 1 && x.t[0].c.p < 0;
        if (neg1) sb(&b, "−");
        else if (x.nt > 1 && x.t[0].c.p < 0) { /* 首项负（全负）：分子整体带负号 */ char t2[100]; snprintf(t2, sizeof t2, "−%s", num); snprintf(num, sizeof num, "%s", t2); }
        if (x.nt > 1) { sb(&b, "("); sb(&b, num); sb(&b, ")"); } else sb(&b, num);
        sb(&b, "/"); sbi(&b, (int64_t)D);
        return;
    }
    for (int i = 0; i < x.nt; i++) {
        const tm_t *t = &x.t[i];
        if (i == 0) { if (t->c.p < 0) sb(&b, "−"); } else sb(&b, t->c.p < 0 ? "−" : "+");
        factors(&b, t, llabs(t->c.p), t->pi > 0 ? t->pi : 0, t->e > 0 ? t->e : 0);
        int dn = (t->c.q != 1) + (t->pi < 0) + (t->e < 0);
        if (dn) {
            sb(&b, "/");
            if (t->c.q != 1) sbi(&b, t->c.q);
            if (t->pi < 0) { sb(&b, "π"); if (t->pi < -1) { sb(&b, "^"); sbi(&b, -t->pi); } }
            if (t->e < 0) { sb(&b, "e"); if (t->e < -1) { sb(&b, "^"); sbi(&b, -t->e); } }
        }
    }
}
static int u8len(const char *s) { int n = 0; for (; *s; s++) if ((*s & 0xC0) != 0x80) n++; return n; }
void calc_present(const calc_val_t *v, bool prefer_dec, char *exact, size_t ce, char *dec, size_t cd)
{
    fmt_dec(v->v, dec, cd);
    exact[0] = 0;
    if (!v->has_x) return;
    char t[128]; exact_text(v, t, sizeof t);
    if (!t[0] || !strcmp(t, dec)) return;
    int run = 0, maxrun = 0; for (const char *q = t; *q; q++) { run = isdigit((unsigned char)*q) ? run + 1 : 0; if (run > maxrun) maxrun = run; }
    if (u8len(t) > 26 || maxrun >= 7) return;
    (void)prefer_dec;   /* 是否优先显示小数由界面决定（输入含小数点时） */
    snprintf(exact, ce, "%s", t);
}
/* 兼容 r1 接口：仅由数值格式化小数，精确形式为空（新代码用 calc_present） */
void calc_format(double v, bool prefer_dec, char *exact, size_t ce, char *dec, size_t cd)
{
    (void)prefer_dec;
    fmt_dec(v, dec, cd);
    exact[0] = 0;
    if (ce) exact[0] = 0;
}

/* ---------- 一元二次 ax²+bx+c（有理系数，精确根） ---------- */
static bool parse_rat(const char *s, rq_t *o)
{
    calc_val_t v;
    if (!calc_eval_x_impl(s, true, NULL, &v)) return false;   /* 已在大栈上（calc_quad_x 经 runner 进来）：不能再嵌套 runner */
    ex_t x = EX(&v);
    if (!israt(&x)) return false;
    *o = ratv(&x);
    return true;
}
static void show(ex_t x, char *o, size_t c)
{
    calc_val_t v = VX(x);
    char ex[64], de[48]; calc_present(&v, false, ex, sizeof ex, de, sizeof de);
    if (ex[0] && u8len(ex) <= 20) snprintf(o, c, "%s", ex); else snprintf(o, c, "%s", de);
}
static int calc_quad_x_impl(const char *as, const char *bs, const char *cs, calc_quadx_t *r);
typedef struct { const char *a, *b, *c; calc_quadx_t *r; int n; } qj_t;
static void q_job(void *x) { qj_t *j = (qj_t *)x; j->n = calc_quad_x_impl(j->a, j->b, j->c, j->r); }
int calc_quad_x(const char *as, const char *bs, const char *cs, calc_quadx_t *r)
{
    qj_t j = {as, bs, cs, r, -2};
    run_big(q_job, &j);
    return j.n;
}
static int calc_quad_x_impl(const char *as, const char *bs, const char *cs, calc_quadx_t *r)
{
    memset(r, 0, sizeof *r);
    rq_t A, B, C;
    if (!parse_rat(as, &A) || !parse_rat(bs, &B) || !parse_rat(cs, &C)) return -2;
    if (A.p == 0) return -1;
    g_err = false;
    rq_t bb, ac, d4, d;
    if (!qmul(B, B, &bb) || !qmul(A, C, &ac) || !qmul(RQ(-4, 1), ac, &d4) || !qadd(bb, d4, &d)) return -2;
    rq_t two, ia; if (!qmul(RQ(2, 1), A, &two) || !qinv(two, &ia)) return -2;
    ex_t IA = XR(ia), NB = XR((rq_t){-B.p, B.q});
    ex_t axis = xmul(NB, IA);
    r->delta = qf(d);
    show(XR(d), r->s_delta, sizeof r->s_delta);
    show(axis, r->s_axis, sizeof r->s_axis);
    ex_t yv = xadd(xmul(XR(A), xmul(axis, axis)), xadd(xmul(XR(B), axis), XR(C)));
    show(yv, r->s_vy, sizeof r->s_vy);
    r->vx = tof(&axis); r->vy = tof(&yv);
    if (r->delta < 0) { r->n = 0; return 0; }
    ex_t s = xpow(XR(d), XR(RQ(1, 2)));
    ex_t x1 = xmul(xadd(NB, xneg(s)), IA), x2 = xmul(xadd(NB, s), IA);
    double v1 = s.ok ? tof(&x1) : (-qf(B) - sqrt(r->delta)) / (2 * qf(A)), v2 = s.ok ? tof(&x2) : (-qf(B) + sqrt(r->delta)) / (2 * qf(A));
    if (v1 > v2) { ex_t t = x1; x1 = x2; x2 = t; double tv = v1; v1 = v2; v2 = tv; }
    r->x1 = v1; r->x2 = v2;
    if (s.ok) { show(x1, r->s_x1, sizeof r->s_x1); show(x2, r->s_x2, sizeof r->s_x2); }
    else { fmt_dec(v1, r->s_x1, sizeof r->s_x1); fmt_dec(v2, r->s_x2, sizeof r->s_x2); }
    r->n = d.p == 0 ? 1 : 2;
    return r->n;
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

/* ================= r3：± 与 1/x（作用于末尾操作数；算完后作用于整个算式），再按一次还原 ================= */
#define MINUS "\xE2\x88\x92"
#define DIVS  "\xC3\xB7"
static bool is_num_ch(char c) { return (c >= '0' && c <= '9') || c == '.'; }
static int match_open(const char *s, int close)
{
    int d = 0;
    for (int i = close; i >= 0; i--) { if (s[i] == ')') d++; else if (s[i] == '(') { if (--d == 0) return i; } }
    return -1;
}
static int match_close(const char *s, int open)
{
    int d = 0;
    for (int i = open; s[i]; i++) { if (s[i] == '(') d++; else if (s[i] == ')') { if (--d == 0) return i; } }
    return -1;
}
static bool ends_with_at(const char *s, int pos, const char *t) { int l = (int)strlen(t); return pos >= l && !strncmp(s + pos - l, t, l); }
/* 末尾操作数的起点；找不到返回 -1 */
static int last_operand(const char *s, int n)
{
    if (!n) return -1;
    if (s[n - 1] == ')') {
        int a = match_open(s, n - 1); if (a < 0) return -1;
        static const char *const FN[] = {"sin\xE2\x81\xBB\xC2\xB9", "cos\xE2\x81\xBB\xC2\xB9", "tan\xE2\x81\xBB\xC2\xB9", "sin", "cos", "tan", "log", "root", "lg", "ln", "\xE2\x88\x9A", "e^", "10^", NULL};
        for (int i = 0; FN[i]; i++) if (ends_with_at(s, a, FN[i])) return a - (int)strlen(FN[i]);
        return a;
    }
    if (is_num_ch(s[n - 1])) { int a = n; while (a > 0 && is_num_ch(s[a - 1])) a--; return a; }
    if (ends_with_at(s, n, "Ans")) return n - 3;
    if (ends_with_at(s, n, "\xCF\x80")) return n - 2;   /* π */
    if (s[n - 1] == 'e') return n - 1;
    return -1;
}
static bool wrapped(const char *s, int a, int n, const char *pre)
{
    int pl = (int)strlen(pre);
    return n - a > pl + 1 && !strncmp(s + a, pre, pl) && s[n - 1] == ')' && match_close(s, a) == n - 1;
}
static bool simple_operand(const char *s)
{
    if (!strcmp(s, "Ans") || !strcmp(s, "\xCF\x80") || !strcmp(s, "e")) return true;
    if (!*s) return false;
    for (; *s; s++) if (!is_num_ch(*s)) return false;
    return true;
}
static bool splice(char *expr, size_t cap, int a, int b, const char *mid)
{
    char out[512];
    int n = snprintf(out, sizeof out, "%.*s%s%s", a, expr, mid, expr + b);
    if (n < 0 || (size_t)n >= cap || n >= (int)sizeof out) return false;
    memcpy(expr, out, (size_t)n + 1); return true;
}
bool calc_toggle(char *expr, size_t cap, int kind)
{
    int n = (int)strlen(expr), a = last_operand(expr, n);
    if (a < 0) return false;
    char op[256]; int ol = n - a; if (ol >= (int)sizeof op) return false;
    memcpy(op, expr + a, ol); op[ol] = 0;
    char mid[300];
    if (kind == 0) {
        if (wrapped(expr, a, n, "(" MINUS)) { snprintf(mid, sizeof mid, "%.*s", ol - 5, op + 4); return splice(expr, cap, a, n, mid); }
        int ml = 3;
        if (a >= ml && !strncmp(expr + a - ml, MINUS, ml)) {
            int p = a - ml;   /* 一元负号：在开头、左括号或运算符之后 */
            bool unary = p == 0 || expr[p - 1] == '(' || ends_with_at(expr, p, "+") || ends_with_at(expr, p, MINUS) || ends_with_at(expr, p, "\xC3\x97") || ends_with_at(expr, p, DIVS) || ends_with_at(expr, p, "^");
            if (unary) return splice(expr, cap, p, a, "");
        }
        if (a == 0 || expr[a - 1] == '(') return splice(expr, cap, a, a, MINUS);
        snprintf(mid, sizeof mid, "(" MINUS "%s)", op); return splice(expr, cap, a, n, mid);
    }
    if (wrapped(expr, a, n, "(1" DIVS)) { snprintf(mid, sizeof mid, "%.*s", ol - 5, op + 4); return splice(expr, cap, a, n, mid); }
    snprintf(mid, sizeof mid, "(1" DIVS "%s)", op); return splice(expr, cap, a, n, mid);
}
bool calc_toggle_whole(char *expr, size_t cap, int kind)
{
    int n = (int)strlen(expr); if (!n) return false;
    char t[300];
    if (kind == 0) {
        if (!strncmp(expr, MINUS "(", 4) && match_close(expr, 3) == n - 1) { snprintf(t, sizeof t, "%.*s", n - 5, expr + 4); }
        else if (!strncmp(expr, MINUS, 3) && simple_operand(expr + 3)) snprintf(t, sizeof t, "%s", expr + 3);
        else if (simple_operand(expr)) snprintf(t, sizeof t, MINUS "%s", expr);
        else snprintf(t, sizeof t, MINUS "(%s)", expr);
    } else {
        if (wrapped(expr, 0, n, "(1" DIVS)) {
            snprintf(t, sizeof t, "%.*s", n - 5, expr + 4);
            int tl = (int)strlen(t);
            if (tl > 2 && t[0] == '(' && match_close(t, 0) == tl - 1) { memmove(t, t + 1, tl - 2); t[tl - 2] = 0; }
        } else if (simple_operand(expr)) snprintf(t, sizeof t, "(1" DIVS "%s)", expr);
        else snprintf(t, sizeof t, "(1" DIVS "(%s))", expr);
    }
    if (strlen(t) >= cap) return false;
    strcpy(expr, t); return true;
}
