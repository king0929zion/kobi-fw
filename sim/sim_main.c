/* Kobi OS 无头模拟器：与固件同一份 UI 代码，虚拟时钟驱动，按脚本截图（PPM）并统计刷新数据量。
 * 用法：kobi_sim <script.txt> <outdir> */
#include "lvgl.h"
#include "kui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint32_t vt;                   /* 虚拟毫秒 */
static uint32_t tick_cb(void) { return vt; }
static uint16_t FB[240][320];
static uint8_t BUF[320 * 240 * 2];
static uint64_t flushed_px;          /* 统计：送屏像素数 */
static int flush_calls;
static lv_display_t *disp;
static lv_point_t ptr; static bool ptr_down;
extern int sim_brightness;

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    int w = lv_area_get_width(a);
    for (int y = a->y1; y <= a->y2; y++)
        memcpy(&FB[y][a->x1], px + (size_t)(y - a->y1) * w * 2, (size_t)w * 2);
    flushed_px += (uint64_t)w * lv_area_get_height(a);
    flush_calls++;
    lv_display_flush_ready(d);
}
static void read_ptr(lv_indev_t *i, lv_indev_data_t *d) { (void)i; d->point = ptr; d->state = ptr_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED; }

static double cpu_ms;
static void step(int ms)
{
    for (int t = 0; t < ms; t += 4) {
        vt += 4;
        clock_t c0 = clock();
        lv_timer_handler();
        cpu_ms += (clock() - c0) * 1000.0 / CLOCKS_PER_SEC;
    }
}
static void shot(const char *dir, const char *name)
{
    lv_refr_now(disp);
    char p[512]; snprintf(p, sizeof p, "%s/%s.ppm", dir, name);
    FILE *f = fopen(p, "wb");
    if (!f) { printf("无法写 %s\n", p); return; }
    fprintf(f, "P6\n320 240\n255\n");
    float k = sim_brightness / 100.f; k = .4f + .6f * k;   /* 近似背光（仅供观感） */
    k = 1;
    for (int y = 0; y < 240; y++) for (int x = 0; x < 320; x++) {
        uint16_t c = FB[y][x];
        uint8_t r = (uint8_t)(((c >> 11) & 31) * 255 / 31 * k), g = (uint8_t)(((c >> 5) & 63) * 255 / 63 * k), b = (uint8_t)((c & 31) * 255 / 31 * k);
        fputc(r, f); fputc(g, f); fputc(b, f);
    }
    fclose(f);
    printf("shot %s\n", name);
}

static const kui_page_def_t *page_by_id(const char *id) { return kui_page_find(id); }

int main(int argc, char **argv)
{
    if (argc < 3) { printf("用法: kobi_sim script outdir\n"); return 1; }
    srand(7);
    lv_init();
    lv_tick_set_cb(tick_cb);
    disp = lv_display_create(320, 240);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(disp, BUF, NULL, sizeof BUF, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(disp, flush);
    lv_indev_t *in = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(in, read_ptr);
    kui_start();
    FILE *sc = fopen(argv[1], "r");
    if (!sc) { printf("无脚本\n"); return 1; }
    char line[256];
    bool booted = false;
    while (fgets(line, sizeof line, sc)) {
        char cmd[32] = {0}, a[128] = {0}; int x = 0, y = 0;
        if (line[0] == '#' || sscanf(line, "%31s", cmd) != 1) continue;
        if (!strcmp(cmd, "boot")) { boot_start(NULL); booted = true; }
        else if (!strcmp(cmd, "wait")) { sscanf(line, "%*s %d", &x); step(x); }
        else if (!strcmp(cmd, "theme")) { sscanf(line, "%*s %127s", a); kui_set_theme(!strcmp(a, "dark")); step(50); }
        else if (!strcmp(cmd, "home")) { nav_home(); step(50); }
        else if (!strcmp(cmd, "go")) {
            sscanf(line, "%*s %127s", a);
            if (!strcmp(a, "ai") || !strcmp(a, "apps") || !strcmp(a, "control")) {
                nav_home(); step(20);
                nav_desk_begin(a); nav_desk_drag(1); nav_desk_release(1, 1);
            } else if (!strcmp(a, "keyboard")) {
                kui_keyboard_open("输入问题", "hello", false, NULL, NULL);
            } else if (!strcmp(a, "kbpw")) {
                kui_keyboard_open("Kobi-Home", "secret", true, NULL, NULL);
            } else {
                const kui_page_def_t *p = page_by_id(a);
                if (p) nav_go(p, NULL, VIA_SUB); else printf("未知页面 %s\n", a);
            }
        }
        else if (!strcmp(cmd, "back")) nav_back();
        else if (!strcmp(cmd, "press")) { sscanf(line, "%*s %d %d", &x, &y); ptr.x = x; ptr.y = y; ptr_down = true; step(20); }
        else if (!strcmp(cmd, "move")) { sscanf(line, "%*s %d %d", &x, &y); ptr.x = x; ptr.y = y; step(16); }
        else if (!strcmp(cmd, "release")) { ptr_down = false; step(20); }
        else if (!strcmp(cmd, "shot")) { sscanf(line, "%*s %127s", a); shot(argv[2], a); }
        else if (!strcmp(cmd, "stats")) {
            /* 统计接下来 N 毫秒的刷新数据量 → 估算 SPI 带宽占用 */
            sscanf(line, "%*s %d %127s", &x, a);
            flushed_px = 0; flush_calls = 0; cpu_ms = 0;
            step(x);
            double bytes = flushed_px * 2.0, sec = x / 1000.0;
            double spi_ms_per_s = bytes * 8 / 80e6 * 1000 / sec;   /* 80MHz SPI */
            printf("STATS %s: %d ms 内送屏 %.0f 像素（%.1f KB/s），SPI@80MHz 占用约 %.0f ms/s，等效满屏帧 %.1f/s，主机渲染 CPU %.1f ms/s\n",
                   a, x, (double)flushed_px, bytes / 1024 / sec, spi_ms_per_s, flushed_px / 76800.0 / sec, cpu_ms / sec);
        }
    }
    (void)booted;
    fclose(sc);
    return 0;
}
