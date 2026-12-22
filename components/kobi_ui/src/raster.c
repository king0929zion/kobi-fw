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
    if (s->x == s->t && s->v == 0) return;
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

/* ---------------- 光栅化 ----------------
 * r4.3.1：覆盖率累积改为 Q16 定点（1.0 = 65536）。每条边在每一行的贡献先用浮点算出各段比例，再转成整数，
 * 最后一段取「本行总量 − 已加部分」，保证一行之内正负贡献精确相消（累加到最后一列归零），于是填充只需扫描写到过的列范围。
 * 与 r4.3 浮点版的覆盖率差 ≤ 1/65536，换算成 8 位 alpha 最多差 1。 */
#define RZ_ONE 65536
static void rz_reset_bounds(rz_t *r) { r->ux0 = r->w + 3; r->ux1 = -1; r->uy0 = r->h; r->uy1 = -1; }
bool rz_init(rz_t *r, int w, int h)
{
    r->acc = NULL;
    if (w <= 0 || h <= 0 || w > 32767 || (size_t)h > SIZE_MAX / sizeof(int32_t) / (w + 3)) return false;
    r->w = w; r->h = h;
    r->acc = (int32_t *)calloc((size_t)(w + 3) * h, sizeof(int32_t));
    rz_reset_bounds(r);
    return r->acc != NULL;
}
void rz_free(rz_t *r) { free(r->acc); r->acc = NULL; }
static inline int32_t q16(float f) { return (int32_t)(f * (float)RZ_ONE + (f >= 0 ? .5f : -.5f)); }

static void line_at(rz_t *r, float x0p, float y0p, float x1p, float y1p, int top)
{
    if (fabsf(y0p - y1p) <= 1e-6f) return;
    float W = (float)r->w;
    /* 横向裁剪到 [0,w]：超出左右边界的部分按边界列累积，不影响可见区域覆盖率 */
    float dir, ax, ay, bx, by;
    if (y0p < y1p) { dir = 1.f; ax = x0p; ay = y0p; bx = x1p; by = y1p; }
    else { dir = -1.f; ax = x1p; ay = y1p; bx = x0p; by = y0p; }
    if (by <= top || ay >= top + r->h) return;
    float dxdy = (bx - ax) / (by - ay);
    float x = ax;
    if (ay < 0) { x -= ay * dxdy; }
    int ystart = ay < 0 ? 0 : (int)ay;
    int yend = by > top + r->h ? top + r->h : (int)ceilf(by);
    /* Keep absolute coordinates and the original summation order at strip seams. */
    while (ystart < top) {
        float lo = (float)ystart > ay ? (float)ystart : ay;
        x += dxdy * ((float)(ystart + 1) - lo);
        ++ystart;
    }
    if (ystart >= yend) return;
    const int stride = r->w + 3;
    if (ystart - top < r->uy0) r->uy0 = ystart - top;
    if (yend - 1 - top > r->uy1) r->uy1 = yend - 1 - top;
    for (int y = ystart; y < yend; y++) {
        int32_t *row = r->acc + (size_t)(y - top) * stride;
        float ylo = (float)y > ay ? (float)y : ay;
        float yhi = (float)(y + 1) < by ? (float)(y + 1) : by;
        float dy = yhi - ylo;
        float xnext = x + dxdy * dy;
        float d = dy * dir;
        int32_t D = q16(d);                       /* 本行这条边的总贡献（定点） */
        float x0 = x < xnext ? x : xnext, x1 = x < xnext ? xnext : x;
        if (x0 < 0) x0 = 0;
        if (x1 < 0) x1 = 0;
        if (x0 > W) x0 = W;
        if (x1 > W) x1 = W;
        float x0floor = floorf(x0); int x0i = (int)x0floor;
        float x1ceil = ceilf(x1); int x1i = (int)x1ceil;
        if (x1i <= x0i + 1) {
            float xmf = 0.5f * (x0 + x1) - x0floor;
            int32_t b = q16(d * xmf);
            row[x0i] += D - b;
            row[x0i + 1] += b;
            if (x0i < r->ux0) r->ux0 = x0i;
            if (x0i + 1 > r->ux1) r->ux1 = x0i + 1;
        } else {
            float s = 1.f / (x1 - x0);
            float x0f = x0 - x0floor;
            float a0 = 0.5f * s * (1 - x0f) * (1 - x0f);
            float x1f = x1 - x1ceil + 1.f;
            float am = 0.5f * s * x1f * x1f;
            int32_t A0 = q16(d * a0), AM = q16(d * am);
            row[x0i] += A0;
            if (x1i == x0i + 2) row[x0i + 1] += D - A0 - AM;
            else {
                float a1 = s * (1.5f - x0f);
                int32_t A1 = q16(d * (a1 - a0)), S = q16(d * s);
                row[x0i + 1] += A1;
                int32_t used = A0 + A1 + AM;
                for (int xi = x0i + 2; xi < x1i - 1; xi++) { row[xi] += S; used += S; }
                row[x1i - 1] += D - used;            /* 余量补到这一格：整行贡献精确等于 D */
            }
            row[x1i] += AM;
            if (x0i < r->ux0) r->ux0 = x0i;
            if (x1i > r->ux1) r->ux1 = x1i;
        }
        x = xnext;
    }
}

void rz_line(rz_t *r, float x0, float y0, float x1, float y1)
{
    line_at(r, x0, y0, x1, y1, 0);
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
    const uint32_t rgb = (cr << 16) | (cg << 8) | cb;
    if (r->uy1 < r->uy0 || r->ux1 < r->ux0) { rz_reset_bounds(r); return; }
    int32_t oq = q16(opa < 0 ? 0 : opa > 1 ? 1 : opa);
    const int32_t skip = 262;                        /* 0.004 × 65536：与浮点版的「cov < 0.004 不画」相同 */
    int xa = r->ux0, xb = r->ux1;                    /* 写到过的列（含 x1i，可能到 w） */
    int xe = xb < r->w - 1 ? xb : r->w - 1;          /* 画布内最后一列 */
    for (int y = r->uy0; y <= r->uy1; y++) {
        int32_t *row = r->acc + (size_t)y * stride;
        int32_t acc = 0;
        uint32_t *d = dst + (size_t)y * r->w;
        int first = xe + 1, last = -1;
        for (int x = xa; x <= xe; x++) {
            acc += row[x]; row[x] = 0;
            int32_t cov = acc < 0 ? -acc : acc; if (cov > RZ_ONE) cov = RZ_ONE;
            if (oq != RZ_ONE) cov = (int32_t)(((int64_t)cov * oq) >> 16);
            if (cov < skip) continue;
            uint32_t sa = (uint32_t)((cov * 255 + 32768) >> 16);
            if (x < first) first = x;
            last = x;
            if (sa == 255) { d[x] = 0xff000000u | rgb; continue; }
            uint32_t p = d[x];
            uint32_t da = p >> 24;
            if (!da) { d[x] = (sa << 24) | rgb; }
            else {
                /* 非预乘 src-over */
                uint32_t oa = sa + da * (255 - sa) / 255;
                uint32_t dr = (p >> 16) & 255, dg = (p >> 8) & 255, db = p & 255;
                uint32_t wr = sa * 255, wd = da * (255 - sa);
                uint32_t den = wr + wd;
                uint32_t nr = (cr * wr + dr * wd) / den, ng = (cg * wr + dg * wd) / den, nb = (cb * wr + db * wd) / den;
                d[x] = (oa << 24) | (nr << 16) | (ng << 8) | nb;
            }
        }
        for (int x = xe + 1; x <= xb; x++) row[x] = 0;   /* 画布右侧之外的累积格 */
        if (bbox && last >= first) {
            if (first < bbox[0]) bbox[0] = first;
            if (last > bbox[2]) bbox[2] = last;
            if (y < bbox[1]) bbox[1] = y;
            if (y > bbox[3]) bbox[3] = y;
        }
    }
    rz_reset_bounds(r);
}

void rz_paint(rz_t *r, uint32_t *dst, int height, const float *xy, int n,
              lv_color_t color, float opacity, int *bbox)
{
    if (!r->acc || n < 3 || height <= 0) return;
    float low = xy[1], high = xy[1];
    for (int i = 1; i < n; ++i) {
        float y = xy[2*i+1];
        if (y < low) low = y;
        if (y > high) high = y;
    }
    if (high <= 0 || low >= height) return;
    int rows = r->h;
    for (int top = low > 0 ? (int)low : 0; top < height && top < high; top += rows) {
        r->h = height - top < rows ? height - top : rows;
        rz_reset_bounds(r);
        for (int i = 0; i < n; ++i) {
            int j = i + 1 == n ? 0 : i + 1;
            float a = xy[2*i+1], b = xy[2*j+1];
            if ((a <= top && b <= top) || (a >= top+r->h && b >= top+r->h)) continue;
            line_at(r, xy[2*i], a, xy[2*j], b, top);
        }
        int bb[4] = {r->w, r->h, -1, -1};
        rz_fill_argb(r, dst + (size_t)top*r->w, color, opacity, bb);
        if (bbox && bb[2] >= bb[0]) {
            if (bb[0] < bbox[0]) bbox[0] = bb[0];
            if (top+bb[1] < bbox[1]) bbox[1] = top+bb[1];
            if (bb[2] > bbox[2]) bbox[2] = bb[2];
            if (top+bb[3] > bbox[3]) bbox[3] = top+bb[3];
        }
    }
    r->h = rows;
    rz_reset_bounds(r);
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
    if (!rz_init(&r, size, size < KOBI_RASTER_ROWS ? size : KOBI_RASTER_ROWS)) return NULL;
    uint32_t *argb = (uint32_t *)calloc((size_t)size * size, 4);
    uint8_t *a8 = (uint8_t *)malloc((size_t)size * size);
    if (!argb || !a8) { rz_free(&r); free(argb); free(a8); return NULL; }
    rz_paint(&r, argb, size, flat, n, lv_color_white(), 1.f, NULL);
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
