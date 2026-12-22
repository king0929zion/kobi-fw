/* Compare against the full-frame Q16 path with the same geometry, clip, backing
 * pixels and source-over blend. Exercise odd widths, last strips and empty rows. */
#include "kui.h"
#include "kobi_engine.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

static uint32_t seed = 0x25e5;
static float sample(void)
{
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) / 16777216.f;
}
static void compare(int w, int h, int rows)
{
    rz_t whole, strip;
    assert(rz_init(&whole, w, h));
    assert(rz_init(&strip, w, rows));
    size_t bytes = (size_t)w * h * 4;
    uint32_t *a = calloc(1, bytes), *b = calloc(1, bytes);
    assert(a && b);
    for (int rep = 0; rep < 500; ++rep) {
        float pts[640];
        int n = 3 + (int)(sample() * 318);
        float cx = (sample()*1.5f-.25f)*w, cy = (sample()*1.5f-.25f)*h;
        for (int i=0; i<n; ++i) {
            float theta = 6.2831853f*i/n;
            float r = .05f + .62f * sample();
            pts[2*i] = cx + w * r * cosf(theta);
            pts[2*i+1] = cy + h * r * sinf(theta);
            if (rep % 9 == 0) pts[2*i+1] = roundf(pts[2*i+1]);
        }
        int ba[4]={w,h,-1,-1}, bb[4]={w,h,-1,-1};
        lv_color_t color = {.red = rep % 255, .blue = 22, .green = 231};
        float opacity = rep % 2 ? 1 : sample();
        rz_poly(&whole, pts, n);
        rz_fill_argb(&whole, a, color, opacity, ba);
        rz_paint(&strip, b, h, pts, n, color, opacity, bb);
        assert(!memcmp(ba, bb, sizeof ba));
        assert(!memcmp(a, b, bytes));
        assert(strip.h == rows);
        for (int i=0; i<(w+3)*rows; ++i) assert(!strip.acc[i]);
    }
    free(a); free(b); rz_free(&whole); rz_free(&strip);
}
int main(void)
{
    compare(170,170,KOBI_RASTER_ROWS);
    compare(158,158,KOBI_RASTER_ROWS);
    compare(46,46,KOBI_RASTER_ROWS);
    compare(37,73,7);
    compare(15,13,1);
    compare(111,7,KOBI_RASTER_ROWS);
    puts("3000 strip raster comparisons passed");
    return 0;
}
