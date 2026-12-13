#include <math.h>
/* Kobi OS 无头模拟器：与固件同一份 UI 代码，虚拟时钟驱动，按脚本截图（PPM）并统计刷新数据量。
 * 用法：kobi_sim <script.txt> <outdir> */
#include "kobi_voice.h"
#include "lvgl.h"
#include "kui.h"
#include "kapi.h"
#include "kobi_r3.h"
#include "cJSON.h"
#include "kbub.h"
#include "kenv.h"
#include "kres.h"
#include <stdio.h>
#include <unistd.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
static unsigned tree_size(lv_obj_t *obj)
{
    unsigned n=1;
    for (int i=0;i<lv_obj_get_child_count(obj);i++) n+=tree_size(lv_obj_get_child(obj,i));
    return n;
}
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint32_t vt;                   /* 虚拟毫秒 */
static uint32_t tick_cb(void) { return vt; }
static uint16_t FB[240][320];
static uint8_t BUF[240 * 52 * 2];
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
    float k = 1;
    { extern int r43_power_state_i(void); int ps = r43_power_state_i();   /* r4.3：暗屏 / 夜间截图按背光近似压暗（感知亮度 ≈ sqrt），其余截图不变 */
      if (ps == 1 || ps == 3) { k = sim_brightness / 100.f; if (k < 0) k = 0; k = sqrtf(k); } }
    for (int y = 0; y < 240; y++) for (int x = 0; x < 320; x++) {
        uint16_t c = FB[y][x];
        uint8_t r = (uint8_t)(((c >> 11) & 31) * 255 / 31 * k), g = (uint8_t)(((c >> 5) & 63) * 255 / 63 * k), b = (uint8_t)((c & 31) * 255 / 31 * k);
        fputc(r, f); fputc(g, f); fputc(b, f);
    }
    fclose(f);
    printf("shot %s\n", name);
}

static const kui_page_def_t *page_by_id(const char *id) { return kui_page_find(id); }
extern const char *kapi_dev_cur_expr(void);

/* ---------------- r4.0 HTTP 联调模式：实时驱动 LVGL，/api/v1 交给 kapi（与固件同一份 C 实现） ---------------- */
#include <pthread.h>
#include <sys/stat.h>
#include <sys/time.h>
static pthread_mutex_t s_mx = PTHREAD_MUTEX_INITIALIZER;
static void mx_lock(void) { pthread_mutex_lock(&s_mx); }
static void mx_unlock(void) { pthread_mutex_unlock(&s_mx); }
static const char *s_shot_dir;
/* 模拟器专用调试接口（kapi_http.c 调用）：/__sim/shot?name=x 截图，/__sim/page?id=clock 打开页面 */
bool sim_http_debug(const char *path, const char *query, char *out, size_t cap)
{
    char v[96] = ""; if (query) { const char *p = strchr(query, '='); if (p) snprintf(v, sizeof v, "%s", p + 1); }
    if (!strcmp(path, "/__sim/shot")) { mkdir(s_shot_dir, 0755); step(400); shot(s_shot_dir, v[0] ? v : "shot"); snprintf(out, cap, "{\"ok\":true,\"file\":\"%s/%s.ppm\"}", s_shot_dir, v); return true; }
    if (!strcmp(path, "/__sim/state")) {
        extern int sim_brightness; extern bool kapi_dev_aod_on(void); extern kapi_ext_t g_ext;
        extern bool sim_ntp_on, sim_mdns_paired; extern int sim_ntp_starts, sim_beeps; extern kv_settings_t g_kvset; extern float sim_tts_last_speed;
        const char *tz = getenv("TZ");
        /* r4.0 五项设置的设备侧生效状态：fontBody/fontBubble = 当前正文/气泡字体行高对应的像素档；ntp = SNTP 是否在跑；
         * ttsRate = 语音管线下一次合成会发的 rate；beeps = 提示音累计次数；expr = Kobi 最近的表情 */
        int fb = kapi_font_px(g_ext.font_size, KAPI_FONT_BODY), fu = kapi_font_px(g_ext.font_size, KAPI_FONT_BUBBLE);
        snprintf(out, cap, "{\"backlight\":%d,\"dark\":%s,\"top\":\"%s\",\"screenOff\":%s,\"aod\":%s,\"deco\":%d,\"shape\":%d,\"tz\":\"%s\",\"tzMin\":%d,\"volume\":%d,\"name\":\"%s\",\"animSpeed\":%d,\"idleOff\":%d,\"dnd\":%s,"
                 "\"fontBody\":%d,\"fontBubble\":%d,\"fontBodyLine\":%d,\"ntp\":%s,\"ntpStarts\":%d,\"ttsRate\":%.2f,\"ttsLastSpeed\":%.2f,\"unit\":\"%s\",\"remindWay\":%d,\"beeps\":%d,\"expr\":\"%s\",\"mdnsPaired\":%s}",
                 sim_brightness, T.dark ? "true" : "false", nav_top_id(), kui_screen_is_off() ? "true" : "false", kapi_dev_aod_on() ? "true" : "false", g_set.deco, g_set.shape, tz ? tz : "", g_set.tz, g_set.volume, g_set.kobi_name, g_ext.anim_speed, g_set.idle_off_s, kapi_dnd_now() ? "true" : "false",
                 fb, fu, (int)lv_font_get_line_height(kui_font_body()), sim_ntp_on ? "true" : "false", sim_ntp_starts, kv_tts_rate(g_kvset.tts_speed), sim_tts_last_speed, g_ext.unit ? "f" : "c", g_ext.remind_way, sim_beeps, kapi_dev_cur_expr(), sim_mdns_paired ? "true" : "false");
        return true;
    }
    if (!strcmp(path, "/__sim/time")) { extern int sim_hour, sim_min; sscanf(v, "%d:%d", &sim_hour, &sim_min); step(1200); snprintf(out, cap, "{\"ok\":true}"); return true; }
    if (!strcmp(path, "/__sim/theme")) { kui_set_theme(!strcmp(v, "dark")); step(300); snprintf(out, cap, "{\"ok\":true}"); return true; }   /* 模拟在设备上切换深浅色 */
    if (!strcmp(path, "/__sim/nvs")) {
        snprintf(out, cap, "{\"brightness\":%d,\"tz\":%d}", hal_kv_get_i32("bright", -1), hal_kv_get_i32("tz", -9999));
        return true;
    }
    if (!strcmp(path, "/__sim/bright")) { g_set.brightness = atoi(v); hal_backlight_set(g_set.brightness); kui_settings_save(); snprintf(out, cap, "{\"ok\":true}"); return true; }   /* 模拟设备控制中心拖亮度 */
    if (!strcmp(path, "/__sim/screenoff")) { kui_screen_off(!strcmp(v, "1")); step(300); snprintf(out, cap, "{\"ok\":true}"); return true; }
    if (!strcmp(path, "/__sim/tap")) { int x = 160, y = 30; sscanf(v, "%d,%d", &x, &y); ptr.x = x; ptr.y = y; ptr_down = true; step(80); ptr_down = false; step(300); snprintf(out, cap, "{\"ok\":true}"); return true; }
    if (!strcmp(path, "/__sim/shootmode")) { kui_shoot_mode = atoi(v) != 0; snprintf(out, cap, "{\"ok\":true}"); return true; }
    if (!strcmp(path, "/__sim/page")) {   /* id 或 id:参数（如 noteEdit:<便签 id>） */
        intptr_t prm = 0; char *c = strchr(v, ':'); if (c) { *c = 0; prm = atol(c + 1); }
        const kui_page_def_t *pg = page_by_id(v); if (pg) { nav_home(); step(400); if (strcmp(v, "desktop")) { nav_go(pg, (void *)prm, VIA_SUB); step(600); } }
        snprintf(out, cap, "{\"ok\":%s}", pg ? "true" : "false"); return true;
    }
    if (!strcmp(path, "/__sim/labels")) {   /* 当前屏幕（含浮层）上所有可见文字标签，JSON 数组 —— 端到端断言「设备上显示的是什么」 */
        cJSON *a = cJSON_CreateArray(); lv_obj_t *roots[2] = {lv_screen_active(), lv_layer_top()};
        for (int r = 0; r < 2; r++) { lv_obj_t *st[512]; int n = 0; st[n++] = roots[r];
            while (n) { lv_obj_t *o = st[--n]; if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) continue;
                if (lv_obj_check_type(o, &lv_label_class)) cJSON_AddItemToArray(a, cJSON_CreateString(lv_label_get_text(o)));
                for (int i = (int)lv_obj_get_child_count(o) - 1; i >= 0 && n < 512; i--) st[n++] = lv_obj_get_child(o, i); } }
        char *j = cJSON_PrintUnformatted(a); cJSON_Delete(a); snprintf(out, cap, "%s", j ? j : "[]"); free(j); return true;
    }
    if (!strcmp(path, "/__sim/fontcheck")) {   /* 字号 l / xl 的字库完整性：r13 有的字，r15 / r16（含 .fallback）都必须有 */
        extern const lv_font_t kobi_font_r13, kobi_font_r15, kobi_font_r16; lv_font_glyph_dsc_t g; int n13 = 0, m15 = 0, m16 = 0; unsigned first15 = 0, first16 = 0;
        for (uint32_t cp = 0x20; cp < 0x10000; cp++) {
            if (!lv_font_get_glyph_dsc(&kobi_font_r13, &g, cp, 0) || g.is_placeholder) continue;
            n13++;
            if (!lv_font_get_glyph_dsc(&kobi_font_r15, &g, cp, 0) || g.is_placeholder) { if (!m15++) first15 = cp; }
            if (!lv_font_get_glyph_dsc(&kobi_font_r16, &g, cp, 0) || g.is_placeholder) { if (!m16++) first16 = cp; }
        }
        snprintf(out, cap, "{\"r13\":%d,\"missing15\":%d,\"missing16\":%d,\"first15\":%u,\"first16\":%u}", n13, m15, m16, first15, first16); return true;
    }
    if (!strcmp(path, "/__sim/remind")) { extern void calendar_remind_check(void); calendar_remind_check(); step(300); snprintf(out, cap, "{\"ok\":true}"); return true; }   /* 立即做一次日程到点检查 */
    return false;
}
static int http_main(int port, const char *dir)
{
    extern bool kapi_http_start(int port, void (*lock)(void), void (*unlock)(void)); extern bool sim_http_on;
    s_shot_dir = dir; sim_http_on = true;
    mx_lock(); step(100); mx_unlock();
    if (!kapi_http_start(port, mx_lock, mx_unlock)) return 1;
    struct timeval t0; gettimeofday(&t0, NULL);
    for (;;) {
        mx_lock(); step(8); mx_unlock();
        usleep(8000);
    }
    return 0;
}

int main(int argc, char **argv)
{
    bool http = argc >= 3 && !strcmp(argv[1], "--http");   /* r4.0：sim --http 8787 [截图目录] —— App 直接联调模拟器 */
    if (argc < 3) { printf("用法: kobi_sim script outdir | kobi_sim --http <端口> [截图目录]\n"); return 1; }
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
    { extern const char *hal_data_dir(void); char fp[256]; snprintf(fp, sizeof fp, "%s/bt_paired.json", hal_data_dir()); FILE *bf = fopen(fp, "r");
      if (!bf) { bf = fopen(fp, "w"); if (bf) fputs("[{\"n\":\"Kobi Buds\",\"a\":\"A4:C1:38:11:22:33\",\"t\":0}]", bf); }   /* r3.2 公平对照：原型初始已配对 Kobi Buds */
      if (bf) fclose(bf); }
    { extern void kv_sim_port_init(void); kv_sim_port_init(); }   /* r4 语音：无网络无音频的端口 */
    { /* Optional pre-boot NVS/RTC fixture. Values are synthetic timer states. */
        const char *v; int source; long long epoch;
        extern void sim_life_clock(int, int64_t);
        if ((v = getenv("KOBI_SIM_LIFE_CLOCK")) && sscanf(v, "%d %lld", &source, &epoch) == 2) sim_life_clock(source, epoch);
        if ((v = getenv("KOBI_SIM_LIFE_TMR"))) hal_kv_set_str("tmr_st", v);
        if ((v = getenv("KOBI_SIM_LIFE_POMO"))) hal_kv_set_str("pomo_st", v);
        if ((v = getenv("KOBI_SIM_LIFE_DND"))) {
            hal_kv_set_i32("dnd", 1);
            hal_kv_set_i32("dnd_alarm", atoi(v));
        }
    }
    kui_start();
    g_set.bt_on = true;   /* r3.2 公平对照：原型初始状态蓝牙为开（只影响模拟器输入，固件默认值不变） */
    /* r3.2 公平对照：存储页注入与原型相同的示意容量（原型 storage 页：系统 9.6 MB、应用 3.2 MB、便签 0.6 KB、画作 0、聊天与记忆 0.2 KB、临时缓存 1.8 MB + 天气缓存） */
    { extern void storage_inject(const uint64_t v[6]); static const uint64_t V[6] = {10066330, 3355443, 614, 0, 205, 1887437 + 2500}; storage_inject(V); }
    if (http) return http_main(atoi(argv[2]), argc > 3 ? argv[3] : "build-sim/http-shots");
    FILE *sc = fopen(argv[1], "r");
    if (!sc) { printf("无脚本\n"); return 1; }
    char line[256];
    bool booted = false;
    lv_obj_t *fit_panel = NULL; kobi_t *fit_kobi = NULL;
    while (fgets(line, sizeof line, sc)) {
        char cmd[32] = {0}, a[128] = {0}; int x = 0, y = 0;
        if (line[0] == '#' || sscanf(line, "%31s", cmd) != 1) continue;
        if (!strcmp(cmd, "boot")) { boot_start(NULL); booted = true; }
        else if (!strcmp(cmd, "wait")) { sscanf(line, "%*s %d", &x); step(x); }
        else if (!strcmp(cmd, "time")) { extern int sim_hour, sim_min; sscanf(line, "%*s %d:%d", &sim_hour, &sim_min); }   /* r3.2：冻结时间与原型参考截图的拍摄时刻一致 */
        else if (!strcmp(cmd, "rlead")) { extern kapi_ext_t g_ext; sscanf(line, "%*s %d", &x); g_ext.remind_lead = x; }   /* r4.1：设置 sched.remindLead（公平对照：原型的模拟数据是「提前 15 分钟」） */
        else if (!strcmp(cmd, "lifeclock")) {
            extern void sim_life_clock(int, int64_t);
            long long epoch; if (sscanf(line, "%*s %d %lld", &x, &epoch) == 2) sim_life_clock(x, epoch);
        }
        else if (!strcmp(cmd, "lifescreen")) { sscanf(line, "%*s %d", &x); kui_screen_off(x != 0); }
        else if (!strcmp(cmd, "lifenoflash")) { extern bool sim_life_fail_nvs; sscanf(line, "%*s %d", &x); sim_life_fail_nvs = x != 0; }
        else if (!strcmp(cmd, "lifecalendar")) { extern void calendar_remind_check(void); calendar_remind_check(); }
        else if (!strcmp(cmd, "lifeprobe")) {
            extern bool kui_sim_has_banner(void); extern int kui_sim_notif_count(void), sim_beeps;
            extern void tools_status_json(int, cJSON *);
            cJSON *o = cJSON_CreateObject();
            tools_status_json(1, cJSON_AddObjectToObject(o, "timer"));
            tools_status_json(0, cJSON_AddObjectToObject(o, "pomo"));
            cJSON_AddBoolToObject(o, "off", kui_screen_is_off());
            cJSON_AddBoolToObject(o, "banner", kui_sim_has_banner());
            cJSON_AddNumberToObject(o, "sounds", sim_beeps);
            cJSON_AddNumberToObject(o, "inbox", kui_sim_notif_count());
            char snapshot[96];
            if (hal_kv_get_str("tmr_st", snapshot, sizeof snapshot)) cJSON_AddStringToObject(o, "timerSnapshot", snapshot);
            if (hal_kv_get_str("pomo_st", snapshot, sizeof snapshot)) cJSON_AddStringToObject(o, "pomoSnapshot", snapshot);
            char *j = cJSON_PrintUnformatted(o); printf("LIFE %s\n", j); free(j); cJSON_Delete(o);
        }
        else if (!strcmp(cmd, "shootmode")) { sscanf(line, "%*s %d", &x); kui_shoot_mode = x != 0; }   /* r3.2：等同原型 ?shoot=1 */
        else if (!strcmp(cmd, "appconn")) { extern void r43_debug_app_connected(void); r43_debug_app_connected(); step(100); }   /* r4.3：模拟 App 刚连上（kapi 判定见 test_r43_api） */
        else if (!strcmp(cmd, "r43set")) { const char *j = strchr(line, '{'); cJSON *o = NULL; int st = j ? kapi_internal("PATCH", "/api/v1/settings", NULL, j, &o) : 400; printf("R43SET %d\n", st); cJSON_Delete(o); step(100); }
        else if (!strcmp(cmd, "kapiget")) { sscanf(line, "%*s %127s", a); char *q = strchr(a, '?'); if (q) *q++ = 0; cJSON *o = NULL; int st = kapi_internal("GET", a, q, NULL, &o); char *s = o ? cJSON_PrintUnformatted(o) : NULL; printf("KAPI %d %s\n", st, s ? s : "null"); free(s); cJSON_Delete(o); }
        else if (!strcmp(cmd, "skip")) { extern int64_t sim_skip_s; sscanf(line, "%*s %d", &x); vt += x; sim_skip_s += x / 1000; step(1100); }   /* r4.3：时间快进（闲置计时） */
        else if (!strcmp(cmd, "r43state")) { cJSON *p = NULL, *m = NULL; kapi_internal("GET", "/api/v1/power", NULL, NULL, &p); kapi_internal("GET", "/api/v1/kobi/mood", NULL, NULL, &m);
            printf("R43 power=%s bl=%d mood=%s expr=%s top=%s\n", cJSON_GetStringValue(cJSON_GetObjectItem(p, "state")), sim_brightness, cJSON_GetStringValue(cJSON_GetObjectItem(m, "state")), cJSON_GetStringValue(cJSON_GetObjectItem(m, "expression")), nav_top_id()); cJSON_Delete(p); cJSON_Delete(m); }
        else if (!strcmp(cmd, "kapi")) { extern void kapi_dev_debug(const char *w); sscanf(line, "%*s %127s", a); kapi_dev_debug(a); step(200); }   /* r4.0 新界面状态 */
        else if (!strcmp(cmd, "decofit")) { /* Deterministic 320x240 LVGL fixture, same body/sticker renderer as firmware. */
            if (sscanf(line, "%*s %d %d", &x, &y) != 2 || x < 0 || x >= 6 || y < 0 || y > 15) return 2;
            if (!fit_panel) {
                fit_panel = kui_obj(lv_layer_top());
                lv_obj_remove_flag(fit_panel, LV_OBJ_FLAG_SCROLLABLE);
                lv_obj_set_pos(fit_panel, 0, 0); lv_obj_set_size(fit_panel, KUI_W, KUI_H);
                lv_obj_set_style_bg_opa(fit_panel, LV_OPA_COVER, 0);
            }
            lv_obj_set_style_bg_color(fit_panel, lv_color_hex(T.dark ? 0x24242D : 0xECEEF4), 0);
            if (fit_kobi) kobi_destroy(fit_kobi);
            fit_kobi = kobi_create_static(fit_panel, 190, kobi_shape_for_setting(x), 160, 121);
            if (!fit_kobi) return 3;
            kobi_set_running(fit_kobi, true);
            kobi_tick(fit_kobi, .55f); /* 2.05 s: beyond the deterministic 1.4–1.58 s blink */
            kobi_set_running(fit_kobi, false);
            kobi_set_deco(fit_kobi, y - 1); step(30);
        }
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
        else if (!strcmp(cmd, "mazeimu")) {
            extern void sim_maze_imu(hal_imu_state_t, float, float, float);
            extern void sim_maze_imu_freeze(void);
            float ax, ay, az;
            bool ok = sscanf(line, "%*s %f %f %f", &ax, &ay, &az) == 3;
            if (ok) sim_maze_imu(HAL_IMU_READY, ax, ay, az);
            else {
                sscanf(line, "%*s %127s", a);
                if (!strcmp(a, "frozen")) sim_maze_imu_freeze();
                else sim_maze_imu(!strcmp(a, "missing") ? HAL_IMU_MISSING
                    : !strcmp(a, "safe") ? HAL_IMU_DISABLED
                    : !strcmp(a, "busy") ? HAL_IMU_RESOURCE : HAL_IMU_RETRY, 0, 0, 0);
            }
        }
        else if (!strcmp(cmd, "mazestate")) { extern void maze_sim_state(void); maze_sim_state(); }
        else if (!strcmp(cmd, "game2048state")) { extern void game2048_sim_state(void); game2048_sim_state(); }
        else if (!strcmp(cmd, "game2048reboot")) { extern void game2048_sim_reboot(void); game2048_sim_reboot(); }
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
                const kui_page_def_t *p = page_by_id(a); int prm = 0;
                sscanf(line, "%*s %*s %d", &prm);   /* r3.2：可选页面参数（如 go noteEdit 1 = 原型拍摄模式打开第一条便签） */
                if (p) nav_go(p, (void *)(intptr_t)prm, VIA_SUB); else printf("未知页面 %s\n", a);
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
        else if (!strcmp(cmd, "kbtest")) {
            sscanf(line, "%*s %127s", a);
            if (!strcmp(a, "empty")) kui_keyboard_open("输入", "", false, NULL, NULL);
            else if (!strcmp(a, "utf8")) kui_keyboard_open("输入", "你好🙂", false, NULL, NULL);
            else if (!strcmp(a, "key")) kui_keyboard_open_ex("Key", "secret", KB_KEY, 128, NULL, NULL);
            else if (!strcmp(a, "url")) kui_keyboard_open_ex("地址", "https://x.y", KB_URL, 128, NULL, NULL);
            else if (!strcmp(a, "forceclose")) kui_keyboard_close();
        }
        else if (!strcmp(cmd, "kbstate")) { extern void kui_kb_sim_state(void); kui_kb_sim_state(); }
        else if (!strcmp(cmd, "press")) { sscanf(line, "%*s %d %d", &x, &y); ptr.x = x; ptr.y = y; ptr_down = true; step(20); }
        else if (!strcmp(cmd, "move")) { sscanf(line, "%*s %d %d", &x, &y); ptr.x = x; ptr.y = y; step(16); }
        else if (!strcmp(cmd, "release")) { ptr_down = false; step(20); }
        /* r4.1 测试命令 */
        else if (!strcmp(cmd, "touchlost")) { lv_indev_reset(NULL, NULL); step(20); }   /* 输入被接管（PRESS_LOST / 重置） */
        else if (!strcmp(cmd, "aiask")) { extern void ai_debug_ask(const char *); const char *q = strchr(line, ' '); if (q) { char b[200]; snprintf(b, sizeof b, "%s", q + 1); b[strcspn(b, "\r\n")] = 0; ai_debug_ask(b); } step(50); }
        else if (!strcmp(cmd, "aidump")) { extern int ai_voice_debug_dump(char *, size_t); static char b[4096]; int n = ai_voice_debug_dump(b, sizeof b); printf("AIDUMP n=%d\n%sAIDUMP-END\n", n, b); }
        else if (!strcmp(cmd, "devstate")) { extern int sim_llm_rounds; printf("DEV bright=%d theme=%d llmRounds=%d top=%s\n", g_set.brightness, g_set.theme, sim_llm_rounds, nav_top_id()); }
        else if (!strcmp(cmd, "bubble")) {   /* bubble <文字>：经 kbub 正常调度（频率 / 静默规则照常） */
            const char *q = strchr(line, ' '); char b[200] = "", why[64] = ""; if (q) snprintf(b, sizeof b, "%s", q + 1); b[strcspn(b, "\r\n")] = 0;
            const kb_item_t *it = kbub_post(KB_SRC_APP, b, 8, false, NULL, why, sizeof why); step(40);
            const kb_item_t *cur = kbub_current();
            printf("BUB posted=%d why=%s shown=%d text=%s\n", it != NULL, why, cur != NULL, cur ? cur->text : "");
        }
        else if (!strcmp(cmd, "bubstate")) { const kb_item_t *cur = kbub_current(); printf("BUBST shown=%d text=%s\n", cur != NULL, cur ? cur->text : ""); }
        else if (!strcmp(cmd, "bubgeom")) {
            extern bool bubble_ui_layout_state(int *, int *, int *, int *, bool *);
            int w, h, x, y; bool more;
            if (bubble_ui_layout_state(&w, &h, &x, &y, &more)) printf("BUBGEOM w=%d h=%d x=%d y=%d more=%d\n", w, h, x, y, more);
            else puts("BUBGEOM hidden");
        }
        else if (!strcmp(cmd, "envstate")) { float t = 0, h = 0; bool ok = kenv_now(&t, &h); printf("ENV state=%d ok=%d t=%.1f h=%.0f\n", (int)kenv_state(), ok, t, h); }
        else if (!strcmp(cmd, "resstate")) printf("RES status=%d fonts=%d\n", (int)kres_status(), kres_font_count());
        else if (!strcmp(cmd, "themestate")) printf("THEME dark=%d body=%02X%02X%02X eye=%02X%02X%02X\n", T.dark, T.kobi_body.red, T.kobi_body.green, T.kobi_body.blue, T.kobi_eye.red, T.kobi_eye.green, T.kobi_eye.blue);
        else if (!strcmp(cmd, "mark")) printf("MARK t=%u desk=%.5f sheet=%.5f top=%s\n", (unsigned)vt, nav_desk_p(), nav_sheet_p(), nav_top_id());
        else if (!strcmp(cmd, "navtrace")) {   /* r4.2 轨迹：navtrace <帧数> —— 每 16 ms 打印一次桌面转场 / 通知面板进度 */
            sscanf(line, "%*s %d", &x);
            for (int i = 0; i < x; i++) { step(16); printf("NAVP t=%u desk=%.5f sheet=%.5f top=%s\n", (unsigned)vt, nav_desk_p(), nav_sheet_p(), nav_top_id()); }
        }
        else if (!strcmp(cmd, "deskstate")) { extern int desk_debug_state(char *, size_t); char b[256]; desk_debug_state(b, sizeof b); printf("DESK %s top=%s\n", b, nav_top_id()); }
        else if (!strcmp(cmd, "artsgen")) {   /* artsgen <n>：写 n 幅不同的作品（ts 递增，第 k 幅一条横线在 y=k） */
            sscanf(line, "%*s %d", &x); char pth[256]; snprintf(pth, sizeof pth, "%s/arts.json", hal_data_dir());
            FILE *f = fopen(pth, "w"); fprintf(f, "[");
            for (int k = 1; k <= x; k++) fprintf(f, "%s{\"id\":%d,\"ts\":%d,\"strokes\":[{\"t\":0,\"c\":%d,\"s\":1,\"p\":[10,%d,300,%d]}]}", k > 1 ? "," : "", k, 1765000000 + k * 60, k % 8, 10 + k * 8, 10 + k * 8);
            fprintf(f, "]"); fclose(f); extern void draw_reload(void); draw_reload(); step(10);
        }
        else if (!strcmp(cmd, "galstate")) { extern int draw_debug_gallery(int *, int *), draw_debug_thumbs(void), draw_debug_art(void); int a1, a2; int n = draw_debug_gallery(&a1, &a2); printf("GAL n=%d first=%d last=%d thumbs=%d art=%d top=%s\n", n, a1, a2, draw_debug_thumbs(), draw_debug_art(), nav_top_id()); }
        else if (!strcmp(cmd, "failwrite")) {   /* failwrite <路径子串|off>：之后路径含该子串的写入失败（kfs_fail_match，模拟存储只读 / I/O 故障） */
            static char fm[64]; sscanf(line, "%*s %63s", fm); kfs_fail_match = strcmp(fm, "off") ? fm : NULL; printf("FAILWRITE %s\n", kfs_fail_match ? kfs_fail_match : "off");
        }
        else if (!strcmp(cmd, "drawnew")) { extern void draw_debug_new(void); draw_debug_new(); step(30); }
        else if (!strcmp(cmd, "drawsave")) { extern void draw_debug_save(void); draw_debug_save(); step(60); }   /* 与点「保存」同一函数 */
        else if (!strcmp(cmd, "drawstate")) {   /* 画布笔画数、当前作品、是否在播放保存成功的 Kobi 探头；磁盘上 arts.json 的作品数与 draw_draft.json 的笔画数 */
            extern int draw_debug_strokes(void), draw_debug_art(void), draw_debug_y0(void); extern bool draw_debug_peek(void);
            char pth[256]; int na = -1, nd = -1;
            snprintf(pth, sizeof pth, "%s/arts.json", hal_data_dir()); FILE *f = fopen(pth, "r");
            if (f) { static char buf[1 << 20]; size_t m = fread(buf, 1, sizeof buf - 1, f); buf[m] = 0; fclose(f); cJSON *j = cJSON_Parse(buf); if (j) { na = cJSON_GetArraySize(j); cJSON_Delete(j); } }
            snprintf(pth, sizeof pth, "%s/draw_draft.json", hal_data_dir()); f = fopen(pth, "r");
            if (f) { static char buf2[1 << 18]; size_t m = fread(buf2, 1, sizeof buf2 - 1, f); buf2[m] = 0; fclose(f); cJSON *j = cJSON_Parse(buf2); if (j) { nd = cJSON_GetArraySize(cJSON_GetObjectItem(j, "strokes")); cJSON_Delete(j); } }
            printf("DRAW y0=%d strokes=%d art=%d peek=%d disk_arts=%d draft_strokes=%d top=%s\n", draw_debug_y0(), draw_debug_strokes(), draw_debug_art(), draw_debug_peek() ? 1 : 0, na, nd, nav_top_id());
        }
        else if (!strcmp(cmd, "galopen")) { extern void draw_debug_open(int); sscanf(line, "%*s %d", &x); draw_debug_open(x); step(400); }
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
        else if (!strcmp(cmd, "checkfb")) {
            static uint16_t partial[240][320];
            lv_refr_now(disp);
            memcpy(partial, FB, sizeof FB);
            lv_obj_invalidate(lv_screen_active());
            lv_refr_now(disp);
            int bad = 0;
            for(int j=0; j<240; j++) for(int i=0; i<320; i++) bad += partial[j][i] != FB[j][i];
            printf("FB mismatch=%d\n",bad);
        }
        else if (!strcmp(cmd, "wxmem")) {
            size_t live=0;
#if defined(__GLIBC__) && defined(__GLIBC_PREREQ)
#if __GLIBC_PREREQ(2,33)
            struct mallinfo2 mem=mallinfo2();
            live=mem.uordblks+mem.hblkhd;
#endif
#endif
            lv_obj_t *root=lv_obj_get_child(nav_layer(),-1);
            printf("WXM top=%s objects=%u heap=%zu rootChildren=%d lastY=%d\n",nav_top_id(),
                tree_size(nav_layer()),live,root ? (int)lv_obj_get_child_count(root) : 0,
                root && lv_obj_get_child_count(root) ? (int)lv_obj_get_y(lv_obj_get_child(root,-1)) : -1);
        }
        else if (!strcmp(cmd, "wxrefresh")) { extern void weather_refresh_now(void); weather_refresh_now(); }
        else if (!strcmp(cmd, "motion")) {
            static uint32_t f;
            sscanf(line,"%*s %127s",a);
            printf("MOTION %s frames=%u px=%llu calls=%d ms=%.3f\n",a,(unsigned)(sim_frames-f),(unsigned long long)flushed_px,flush_calls,cpu_ms);
            f=sim_frames; flushed_px=0; flush_calls=0; cpu_ms=0;
        }
        else if (!strcmp(cmd, "dragbench")) {
            extern uint32_t g_kobi_rend_n;
            uint32_t n0 = g_kobi_rend_n, f0 = sim_frames;
            flushed_px = 0; cpu_ms = 0;
            for (int i = 0; i < 60; ++i) {
                ptr.x = 178 + (i % 20 < 10 ? i % 20 : 20 - i % 20) * 4;
                step(16);
            }
            printf("DRAG frames=%u renders=%u px=%llu cpu_ms=%.2f\n", (unsigned)(sim_frames-f0),
                   (unsigned)(g_kobi_rend_n-n0), (unsigned long long)flushed_px, cpu_ms);
        }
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
