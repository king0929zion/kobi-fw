/* 抗锯齿多边形光栅化（覆盖率累积法，参考 font-rs 的 accumulate 思路）+ M3E 形状 + 弹簧 */
#include "kui.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ---------------- 弹簧 ---------------- */
void spring_step(spring_t *s, float dt)
{
    float c = 2.f * s->z * sqrtf(s->k);
    int n = (int)ceilf(dt * 240.f); if (n < 1) n = 1;
    float h = dt / n;
    for (int i = 0; i < n; i++) { float f = -s->k * (s->x - s->t) - c * s->v; s->v += f * h; s->x += s->v * h; }
}
bool spring_idle(const spring_t *s)
{
    float span = fabsf(s->t) * 1e-4f + 1e-3f;
    return fabsf(s->x - s->t) < span && fabsf(s->v) < span * 20;
}

/* ---------------- 光栅化 ---------------- */
bool rz_init(rz_t *r, int w, int h)
{
    r->w = w; r->h = h;
    r->acc = (float *)calloc((size_t)(w + 3) * h, sizeof(float));
    return r->acc != NULL;
}
void rz_free(rz_t *r) { free(r->acc); r->acc = NULL; }

void rz_line(rz_t *r, float x0p, float y0p, float x1p, float y1p)
{
    if (fabsf(y0p - y1p) <= 1e-6f) return;
    float W = (float)r->w;
    /* 横向裁剪到 [0,w]：超出左右边界的部分按边界列累积，不影响可见区域覆盖率 */
    float dir, ax, ay, bx, by;
    if (y0p < y1p) { dir = 1.f; ax = x0p; ay = y0p; bx = x1p; by = y1p; }
    else { dir = -1.f; ax = x1p; ay = y1p; bx = x0p; by = y0p; }
    if (by <= 0 || ay >= r->h) return;
    float dxdy = (bx - ax) / (by - ay);
    float x = ax;
    if (ay < 0) { x -= ay * dxdy; }
    int ystart = ay < 0 ? 0 : (int)ay;
    int yend = (int)ceilf(by); if (yend > r->h) yend = r->h;
    const int stride = r->w + 3;
    for (int y = ystart; y < yend; y++) {
        float *row = r->acc + (size_t)y * stride;
        float ylo = (float)y > ay ? (float)y : ay;
        float yhi = (float)(y + 1) < by ? (float)(y + 1) : by;
        float dy = yhi - ylo;
        float xnext = x + dxdy * dy;
        float d = dy * dir;
        float x0 = x < xnext ? x : xnext, x1 = x < xnext ? xnext : x;
        if (x0 < 0) x0 = 0;
        if (x1 < 0) x1 = 0;
        if (x0 > W) x0 = W;
        if (x1 > W) x1 = W;
        float x0floor = floorf(x0); int x0i = (int)x0floor;
        float x1ceil = ceilf(x1); int x1i = (int)x1ceil;
        if (x1i <= x0i + 1) {
            float xmf = 0.5f * (x0 + x1) - x0floor;
            row[x0i] += d - d * xmf;
            row[x0i + 1] += d * xmf;
        } else {
            float s = 1.f / (x1 - x0);
            float x0f = x0 - x0floor;
            float a0 = 0.5f * s * (1 - x0f) * (1 - x0f);
            float x1f = x1 - x1ceil + 1.f;
            float am = 0.5f * s * x1f * x1f;
            row[x0i] += d * a0;
            if (x1i == x0i + 2) row[x0i + 1] += d * (1.f - a0 - am);
            else {
                float a1 = s * (1.5f - x0f);
                row[x0i + 1] += d * (a1 - a0);
                for (int xi = x0i + 2; xi < x1i - 1; xi++) row[xi] += d * s;
                float a2 = a1 + (float)(x1i - x0i - 3) * s;
                row[x1i - 1] += d * (1.f - a2 - am);
            }
            row[x1i] += d * am;
        }
        x = xnext;
    }
}

void rz_poly(rz_t *r, const float *xy, int n)
{
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        rz_line(r, xy[2 * i], xy[2 * i + 1], xy[2 * j], xy[2 * j + 1]);
    }
}

void rz_fill_argb(rz_t *r, uint32_t *dst, lv_color_t c, float opa, int *bbox)
{
    const int stride = r->w + 3;
    uint32_t cr = c.red, cg = c.green, cb = c.blue;
    for (int y = 0; y < r->h; y++) {
        float *row = r->acc + (size_t)y * stride;
        float acc = 0;
        uint32_t *d = dst + (size_t)y * r->w;
        bool any = false;
        for (int x = 0; x < r->w; x++) {
            acc += row[x]; row[x] = 0;
            float cov = fabsf(acc); if (cov > 1.f) cov = 1.f;
            cov *= opa;
            if (cov < 0.004f) continue;
            uint32_t sa = (uint32_t)(cov * 255.f + .5f);
            uint32_t p = d[x];
            uint32_t da = p >> 24;
            if (da == 0 || sa == 255) { d[x] = (sa << 24) | (cr << 16) | (cg << 8) | cb; }
            else {
                /* 非预乘 src-over */
                uint32_t oa = sa + da * (255 - sa) / 255;
                uint32_t dr = (p >> 16) & 255, dg = (p >> 8) & 255, db = p & 255;
                uint32_t wr = sa * 255, wd = da * (255 - sa);
                uint32_t den = wr + wd;
                uint32_t nr = (cr * wr + dr * wd) / den, ng = (cg * wr + dg * wd) / den, nb = (cb * wr + db * wd) / den;
                d[x] = (oa << 24) | (nr << 16) | (ng << 8) | nb;
            }
            if (bbox) {
                if (x < bbox[0]) bbox[0] = x;
                if (x > bbox[2]) bbox[2] = x;
                any = true;
            }
        }
        row[r->w] = row[r->w + 1] = row[r->w + 2] = 0;
        if (bbox && any) { if (y < bbox[1]) bbox[1] = y; if (y > bbox[3]) bbox[3] = y; }
    }
}

/* ---------------- Catmull-Rom（与原型 closedPath 相同控制点） ---------------- */
int catmull_flatten(const float *p, int n, float *out, int sub)
{
    const float ten = 1.f / 6.f;
    int k = 0;
    for (int i = 0; i < n; i++) {
        const float *p0 = p + 2 * ((i - 1 + n) % n), *p1 = p + 2 * i, *p2 = p + 2 * ((i + 1) % n), *p3 = p + 2 * ((i + 2) % n);
        float c1x = p1[0] + (p2[0] - p0[0]) * ten, c1y = p1[1] + (p2[1] - p0[1]) * ten;
        float c2x = p2[0] - (p3[0] - p1[0]) * ten, c2y = p2[1] - (p3[1] - p1[1]) * ten;
        for (int s = 0; s < sub; s++) {
            float t = (float)s / sub, u = 1 - t;
            float b0 = u * u * u, b1 = 3 * u * u * t, b2 = 3 * u * t * t, b3 = t * t * t;
            out[k++] = b0 * p1[0] + b1 * c1x + b2 * c2x + b3 * p2[0];
            out[k++] = b0 * p1[1] + b1 * c1y + b2 * c2y + b3 * p2[1];
        }
    }
    return k / 2;
}

/* ---------------- M3E 形状（原型 m3Shape 的极坐标公式） ---------------- */
int m3_shape_points(const char *kind, float size, float *xy)
{
    const int N = 96;
    for (int i = 0; i < N; i++) {
        float a = (float)i / N * 2.f * (float)M_PI, r = 1;
        if (!strcmp(kind, "cookie9")) r = 1 + .075f * cosf(9 * a);
        else if (!strcmp(kind, "cookie12")) r = 1 + .045f * cosf(12 * a);
        else if (!strcmp(kind, "clover")) r = 1 + .17f * cosf(4 * a + (float)M_PI / 4);
        else if (!strcmp(kind, "flower")) r = 1 + .11f * cosf(6 * a);
        else if (!strcmp(kind, "sunny")) r = 1 + .055f * cosf(8 * a);
        else if (!strcmp(kind, "squircle")) { float n = 4.5f; r = powf(powf(fabsf(cosf(a)), n) + powf(fabsf(sinf(a)), n), -1 / n) * .9f; }
        else if (!strcmp(kind, "pill")) { float n = 3; r = powf(powf(fabsf(cosf(a + (float)M_PI / 4) / 1.08f), n) + powf(fabsf(sinf(a + (float)M_PI / 4) / .74f), n), -1 / n) * .93f; }
        else if (!strcmp(kind, "gem")) r = 1 + .06f * cosf(5 * a - (float)M_PI / 2);
        else if (!strcmp(kind, "arch")) { float n = 4; r = powf(powf(fabsf(cosf(a)), n) + powf(fabsf(sinf(a)), n), -1 / n) * .9f; if (sinf(a) < 0) r = .9f; }
        xy[2 * i] = cosf(a) * r * size / 2.2f + size / 2;
        xy[2 * i + 1] = sinf(a) * r * size / 2.2f + size / 2;
    }
    return N;
}

typedef struct { char kind[12]; int size; lv_image_dsc_t dsc; } shape_cache_t;
static shape_cache_t s_cache[24];
static int s_ncache;

const lv_image_dsc_t *m3_shape_img(const char *kind, int size)
{
    for (int i = 0; i < s_ncache; i++) if (s_cache[i].size == size && !strcmp(s_cache[i].kind, kind)) return &s_cache[i].dsc;
    if (s_ncache >= (int)(sizeof s_cache / sizeof s_cache[0])) return NULL;
    float pts[192], flat[96 * 2 * 4];
    m3_shape_points(kind, (float)size, pts);
    int n = catmull_flatten(pts, 96, flat, 4);
    rz_t r;
    if (!rz_init(&r, size, size)) return NULL;
    uint32_t *argb = (uint32_t *)calloc((size_t)size * size, 4);
    uint8_t *a8 = (uint8_t *)malloc((size_t)size * size);
    if (!argb || !a8) { rz_free(&r); free(argb); free(a8); return NULL; }
    rz_poly(&r, flat, n);
    rz_fill_argb(&r, argb, lv_color_white(), 1.f, NULL);
    for (int i = 0; i < size * size; i++) a8[i] = (uint8_t)(argb[i] >> 24);
    free(argb); rz_free(&r);
    shape_cache_t *c = &s_cache[s_ncache++];
    snprintf(c->kind, sizeof c->kind, "%s", kind);
    c->size = size;
    memset(&c->dsc, 0, sizeof c->dsc);
    c->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    c->dsc.header.cf = LV_COLOR_FORMAT_A8;
    c->dsc.header.w = size; c->dsc.header.h = size; c->dsc.header.stride = size;
    c->dsc.data = a8; c->dsc.data_size = (uint32_t)size * size;
    return &c->dsc;
}
