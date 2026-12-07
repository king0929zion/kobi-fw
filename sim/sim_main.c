/* Kobi OS 无头模拟器：与固件同一份 UI 代码，虚拟时钟驱动，按脚本截图（PPM）并统计刷新数据量。
 * 用法：kobi_sim <script.txt> <outdir> */
#include "kobi_voice.h"
#include "lvgl.h"
#include "kui.h"
#include <stdio.h>
#include <unistd.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint32_t vt;                   /* 虚拟毫秒 */
static uint32_t tick_cb(void) { return vt; }
static uint16_t FB[240][320];
static uint8_t BUF[320 * 240 * 2];
static uint64_t flushed_px;          /* 统计：送屏像素数 */
static int flush_calls;
static uint32_t sim_frames;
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
    if (lv_display_flush_is_last(d)) sim_frames++;
    lv_display_flush_ready(d);
}
static void read_ptr(lv_indev_t *i, lv_indev_data_t *d) { (void)i; d->point = ptr; d->state = ptr_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED; }

static double cpu_ms;
static void step(int ms)
{
    for (int t = 0; t < ms; t += 4) {
        vt += 4;
        { extern void sim_ui_drain(void); sim_ui_drain(); }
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
    hal_kv_set_i32("demo", 1);   /* r3：样例数据只在打开「演示数据」时加载；模拟器截图对照原型需要样例 */
    { extern void kv_sim_port_init(void); kv_sim_port_init(); }   /* r4 语音：无网络无音频的端口 */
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
        else if (!strcmp(cmd, "deco")) { sscanf(line, "%*s %d", &x); g_set.deco = x; kui_settings_save(); step(40); }
        else if (!strcmp(cmd, "theme")) { sscanf(line, "%*s %127s", a); kui_set_theme(!strcmp(a, "dark")); step(50); }
        else if (!strcmp(cmd, "home")) { nav_home(); step(50); }
        else if (!strcmp(cmd, "voicecfg")) {   /* r4：加一个通义千问服务商（示例 Key，界面只显示「已配置」） */
            extern bool kui_ai_apply_prov(const char *base, const char *model, const char *key, const char *stt_model);
            kui_ai_apply_prov("https://dashscope.aliyuncs.com/compatible-mode/v1", "qwen-plus", "sk-sim-demo-0000", NULL); step(20);
        }
        else if (!strcmp(cmd, "prov")) {      /* prov <base> <model>：加一个服务商（示例 Key，界面只显示「已配置」） */
            extern bool kui_ai_apply_prov(const char *base, const char *model, const char *key, const char *stt_model);
            char base[128] = {0}, model[64] = {0}; sscanf(line, "%*s %127s %63s", base, model);
            kui_ai_apply_prov(base, model, "sk-sim-demo-0000", NULL); step(20);
        }
        else if (!strcmp(cmd, "vmock")) {     /* r4 联调：服务商与 DashScope 主机都指向本地 mock（测试 Key 只给 mock 选场景，不是真 Key） */
            extern bool kui_ai_apply_prov(const char *base, const char *model, const char *key, const char *stt_model);
            extern kv_settings_t g_kvset; extern void kvui_settings_save(void);
            char key[32] = "sk-ok"; sscanf(line, "%*s %d %31s", &x, key);
            char base[96]; snprintf(base, sizeof base, "http://127.0.0.1:%d/dashscope/v1", x);
            kui_ai_apply_prov(base, "deepseek-chat", key, NULL);
            snprintf(g_kvset.ds_host, sizeof g_kvset.ds_host, "ws://127.0.0.1:%d", x);
            g_kvset.continuous = false; kvui_settings_save(); step(20);
        }
        else if (!strcmp(cmd, "vstart")) {    /* 与唤醒词命中同一路径：免提开始一轮（本地 VAD 判断说完） */
            extern kv_err_t kvui_start(bool ptt); int r = kvui_start(false); printf("VSTART err=%d\n", r); step(8);
        }
        else if (!strcmp(cmd, "vwait")) {     /* vwait <状态字母 ICLTSE> <最长真实毫秒>：真实时间推进 UI，直到语音进入该状态 */
            extern int ai_voice_debug_state(void); static const char C[] = "ICLTSE";
            char want = 'I'; sscanf(line, "%*s %c %d", &want, &x);
            struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0); int el = 0, last = -1; char seq[64] = {0}; int ns = 0;
            for (;;) {
                step(4); usleep(4000);
                int st = ai_voice_debug_state();
                if (st != last && ns < 62) { seq[ns++] = C[st]; last = st; }
                clock_gettime(CLOCK_MONOTONIC, &t1); el = (int)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
                if (C[st] == want && el > 30) break;
                if (el > x) break;
            }
            printf("VWAIT %c: %s，经过 %d ms，状态序列 %s\n", want, C[ai_voice_debug_state()] == want ? "到达" : "超时", el, seq);
        }
        else if (!strcmp(cmd, "vmic")) {      /* 模拟麦克风回到开头（0.5 秒静音后说 1.5 秒）；vmic <播放加速倍数> */
            extern volatile int g_mic_pos, g_speed; x = 20; sscanf(line, "%*s %d", &x); g_mic_pos = 0; g_speed = x > 0 ? x : 1;
        }
        else if (!strcmp(cmd, "vdump")) {
            extern int ai_voice_debug_dump(char *out, size_t cap); static char b[4096]; int n = ai_voice_debug_dump(b, sizeof b);
            printf("VDUMP %d 条\n%s", n, b);
        }
        else if (!strcmp(cmd, "vlogchk")) {   /* 端口日志里不能出现 Key / Bearer */
            extern char g_log[]; printf("VLOGCHK key_in_log=%d bearer_in_log=%d loglen=%d\n", strstr(g_log, "sk-") != NULL, strstr(g_log, "Bearer") != NULL, (int)strlen(g_log));
        }
        else if (!strcmp(cmd, "vmode")) { extern kv_settings_t g_kvset; extern void kvui_settings_save(void); sscanf(line, "%*s %d", &x); g_kvset.mode = x; kvui_settings_save(); step(20); }
        else if (!strcmp(cmd, "vev")) {        /* r4：注入语音事件（界面截图用）：vev <type> <state> <text> */
            extern void ai_voice_event(const kv_event_t *e);
            char t2[200] = {0}; int ty = 0, st = 0; sscanf(line, "%*s %d %d %199[^\n]", &ty, &st, t2);
            kv_event_t ev = {.type = (kv_ev_type_t)ty, .state = (kv_state_t)st, .text = t2[0] ? t2 : NULL, .err = (kv_err_t)st};
            ai_voice_event(&ev); step(30);
        }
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
        else if (!strcmp(cmd, "overlay")) {
            sscanf(line, "%*s %127s", a);
            if (!strcmp(a, "confirm")) kui_confirm("删除这段会话？", "删除后无法恢复。", "删除", true, NULL, NULL);
            else if (!strcmp(a, "menu")) { static const char *const L[] = {"打开", "移到最前", "删除"}, *const I[] = {"apps", "up", "del"}; kui_menu(160, 90, L, I, 3, 2, NULL, NULL); }
            else if (!strcmp(a, "dialog")) { static const char *const L[] = {"仍然保存", "重试"}; static const btn_style_t S[] = {BTN_TEXT, BTN_PTONAL}; kui_dialog_show(kui_dialog("连接失败", "HTTP 401。可以检查地址和密钥后重试。", L, S, 2, NULL, NULL)); }
            else if (!strcmp(a, "toast")) kui_toast("已清理临时缓存");
            else if (!strcmp(a, "banner")) { extern void kui_banner(const char *, const char *, const char *); kui_banner("timer", "计时结束", "05:00 计时已完成"); }
        }
        else if (!strcmp(cmd, "kbtype")) { sscanf(line, "%*s %127s", a); extern void kui_kb_test_type(const char *); kui_kb_test_type(a); }
        else if (!strcmp(cmd, "press")) { sscanf(line, "%*s %d %d", &x, &y); ptr.x = x; ptr.y = y; ptr_down = true; step(20); }
        else if (!strcmp(cmd, "move")) { sscanf(line, "%*s %d %d", &x, &y); ptr.x = x; ptr.y = y; step(16); }
        else if (!strcmp(cmd, "release")) { ptr_down = false; step(20); }
        else if (!strcmp(cmd, "audit")) {
            /* 无阴影自检：遍历当前全部对象，各部件 × 各状态读取计算后的 shadow/outline */
            sscanf(line, "%*s %127s", a);
            static char log[8192]; int nobj = 0;
            int bad = kui_shadow_audit(log, sizeof log, &nobj);
            printf("AUDIT %s: 对象 %d 个，阴影/描边违规 %d 处\n%s", a, nobj, bad, log);
        }
        else if (!strcmp(cmd, "selftest")) {
            /* 自检的自检：故意放一个带阴影的对象，确认能被查出来 */
            lv_obj_t *o = lv_obj_create(lv_screen_active()); lv_obj_remove_style_all(o);
            lv_obj_set_style_shadow_width(o, 8, 0); lv_obj_set_style_shadow_opa(o, 60, 0);
            lv_obj_t *o2 = lv_obj_create(lv_screen_active()); lv_obj_remove_style_all(o2);
            lv_obj_set_style_outline_width(o2, 2, LV_STATE_FOCUSED); lv_obj_set_style_outline_opa(o2, 255, LV_STATE_FOCUSED);
            static char log[2048]; int bad = kui_shadow_audit(log, sizeof log, NULL);
            printf("SELFTEST 故意加入 1 个阴影对象 + 1 个聚焦描边对象 → 查出 %d 处%s\n", bad, bad >= 2 ? "（通过）" : "（失败）");
            lv_obj_delete(o); lv_obj_delete(o2);
        }
        else if (!strcmp(cmd, "fps")) {
            /* 实测：接下来 N 毫秒虚拟时间内，每帧主机渲染耗时 → 估算帧率（不含 SPI 传输） */
            sscanf(line, "%*s %d %127s", &x, a);
            flushed_px = 0; flush_calls = 0; cpu_ms = 0;
            uint32_t frames0 = sim_frames; step(x);
            int fr = (int)(sim_frames - frames0);
            printf("FPS %s: %d ms 内刷新 %d 帧（LVGL 定时 %.1f fps），送屏 %.0f 像素/帧，主机渲染 %.2f ms/帧\n", a, x, fr, fr * 1000.0 / x, fr ? flushed_px / (double)fr : 0, fr ? cpu_ms / fr : 0);
        }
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
