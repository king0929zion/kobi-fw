/* r4.3.1：Kobi 光栅化定点版 vs r4.3 浮点版（随机多边形 300 个，含半透明叠加），每通道差 ≤ 2、累积缓冲清零、bbox 差 ≤ 1 */
#include "kui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
typedef struct { int w, h; float *acc; } orz_t;
bool orz_init(orz_t *r, int w, int h); void orz_poly(orz_t *r, const float *xy, int n); void orz_fill_argb(orz_t *r, uint32_t *dst, lv_color_t c, float opa, int *bbox);
int main(void)
{
    int W = 200, fails = 0; orz_t o; rz_t n; orz_init(&o, W, W); rz_init(&n, W, W);
    uint32_t *a = calloc((size_t)W * W, 4), *b = calloc((size_t)W * W, 4); int maxd = 0; srand(1);
    for (int it = 0; it < 300; it++) {
        float xy[640]; int m = 40 + rand() % 280; float cx = 100 + (rand() % 40 - 20), cy = 100 + (rand() % 40 - 20), r = 30 + rand() % 80, ph = rand() / (float)RAND_MAX;
        for (int i = 0; i < m; i++) { float t = 6.2831853f * i / m, rr = r * (1 + .15f * sinf(3 * t + ph * 6)); xy[2 * i] = cx + rr * cosf(t) + (rand() % 100) / 1000.f; xy[2 * i + 1] = cy + rr * .9f * sinf(t); }
        lv_color_t c; c.red = rand() & 255; c.green = rand() & 255; c.blue = rand() & 255; float op = (rand() % 1000) / 999.f;
        int bo[4] = {W, W, -1, -1}, bn[4] = {W, W, -1, -1};
        orz_poly(&o, xy, m); orz_fill_argb(&o, a, c, op, bo); rz_poly(&n, xy, m); rz_fill_argb(&n, b, c, op, bn);
        for (int i = 0; i < W * W; i++) for (int s = 0; s < 32; s += 8) { int d = abs((int)((a[i] >> s) & 255) - (int)((b[i] >> s) & 255)); if (d > maxd) maxd = d; }
        for (int k = 0; k < 4; k++) if (abs(bo[k] - bn[k]) > 1) { fails++; printf("✗ bbox it %d\n", it); break; }
    }
    for (int i = 0; i < W * (W + 3); i++) if (n.acc[i]) { fails++; printf("✗ 累积缓冲未清零 @%d\n", i); break; }
    if (maxd > 2) { fails++; printf("✗ 每通道最大差 %d > 2\n", maxd); }
    printf("raster 定点 vs 浮点：300 个多边形，每通道最大差 %d，失败 %d\n", maxd, fails);
    return fails != 0;
}
