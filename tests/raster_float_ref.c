/* r4.3.1：r4.3 的浮点光栅化（原样保留作参照），test_raster.c 用它核对定点版的输出 */
#include "lvgl.h"
#include <math.h>
#include <stdlib.h>
#include <stdbool.h>
typedef struct { int w, h; float *acc; } orz_t;
/* ---------------- 光栅化 ---------------- */
bool orz_init(orz_t *r, int w, int h)
{
    r->w = w; r->h = h;
    r->acc = (float *)calloc((size_t)(w + 3) * h, sizeof(float));
    return r->acc != NULL;
}
void orz_free(orz_t *r) { free(r->acc); r->acc = NULL; }

void orz_line(orz_t *r, float x0p, float y0p, float x1p, float y1p)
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

void orz_poly(orz_t *r, const float *xy, int n)
{
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        orz_line(r, xy[2 * i], xy[2 * i + 1], xy[2 * j], xy[2 * j + 1]);
    }
}

void orz_fill_argb(orz_t *r, uint32_t *dst, lv_color_t c, float opa, int *bbox)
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

