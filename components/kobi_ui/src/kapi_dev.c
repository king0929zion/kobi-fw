/* r4.0 设备管理协议 v1：kapi（kobi_core）的宿主实现 —— 把 App 的设置真正应用到设备上，并提供配对码、闹钟、
 * 白日梦/星星生成等设备侧能力。真机与模拟器共用；所有回调都在 UI 线程。 */
#include "kui.h"
#include "kapi.h"
#include <string.h>
#include <stdlib.h>
#include <time.h>

kapi_ext_t g_ext;
int kapi_idle_life(void) { return g_ext.idle_life; }
int kapi_wallpaper(void) { return g_ext.wallpaper; }
int kapi_wall_lift(void) { return g_ext.wall_lift; }
int kapi_anim_speed(void) { return g_ext.anim_speed ? g_ext.anim_speed : 100; }
static int64_t now_s(void) { return (int64_t)time(NULL); }
static void lt(struct tm *t) { hal_time_now(t); }
static void rnd(uint8_t *b, size_t n) { for (size_t i = 0; i < n; i++) { static uint32_t s; if (!s) s = (uint32_t)time(NULL) ^ (lv_tick_get() * 2654435761u); s = (s * 1664525u + 1013904223u) ^ (uint32_t)lv_tick_get(); b[i] = (uint8_t)(s >> 24); } }
#ifndef KOBI_SIM
#include "esp_random.h"
static void rnd_hw(uint8_t *b, size_t n) { esp_fill_random(b, n); }
#endif

/* ---------------- 设置生效 ---------------- */
void kapi_apply_tz(void)
{
    setenv("TZ", KAPI_TZ_POSIX[g_ext.tz_idx], 1); tzset();
    g_set.tz = KAPI_TZ_MIN[g_ext.tz_idx];
}
extern void kvui_apply(void);
extern void desk_wallpaper_apply(void);
extern void clock_settings_changed(void);
extern void notes_font_changed(void);
extern void ai_font_changed(void);
static int s_font;
static void apply(const char *g)
{
    if (!strcmp(g, "display")) {
        if (!kui_screen_is_off()) hal_backlight_set(g_set.brightness);
        hal_volume_set(g_set.volume);
        if (T.dark != (g_set.theme == 1)) {
            kui_theme_apply(g_set.theme == 1); lv_obj_set_style_bg_color(lv_screen_active(), T.bg, 0);
            if (KOBI) kobi_theme_changed(KOBI);
            nav_rebuild();
        } else desk_wallpaper_apply();
        if (s_font != g_ext.font_size) { s_font = g_ext.font_size; notes_font_changed(); ai_font_changed(); }   /* 字号：只在真的变了时重排正在显示的便签 / 对话 */
    } else if (!strcmp(g, "kobi")) {
        static const int SKIN_IDX[] = {0, 1, 6, 2, 3, 7};
        if (KOBI) { kobi_set_shape(KOBI, SKIN_IDX[g_set.shape]); kobi_set_base(KOBI, KAPI_EXPR5[g_ext.expression]); }
    } else if (!strcmp(g, "device")) {
        hal_ble_enable(g_set.bt_on);
        nav_rebuild();
    } else if (!strcmp(g, "clock")) {
        kapi_apply_tz(); clock_settings_changed();
        hal_time_ntp_enable(g_ext.ntp);   /* clock.ntp：开关 SNTP 自动校时（关掉后只用 RTC） */
    } else if (!strcmp(g, "voice")) {
        kvui_apply();
    } else if (!strcmp(g, "weather")) {
        extern void weather_cache_clear(void); weather_cache_clear();
        if (!strcmp(nav_top_id(), "weather")) nav_rebuild();
    }
}
static void changed(const char *w)
{
    bool all = !strcmp(w, "*");
    if (all || !strcmp(w, "notes")) notes_reload();
    if (all || !strcmp(w, "calendar")) calendar_reload();
    if (all || !strcmp(w, "ai")) kui_ai_load();
    if (all) { draw_reload(); chats_reload(); ltm_reload(); }
    if (all || !strcmp(w, "alarms") || !strcmp(w, "stars") || !strcmp(w, "dreams")) {
        const char *top = nav_top_id();
        if (!strcmp(top, "alarms") || !strcmp(top, "memory") || !strcmp(top, "notes") || !strcmp(top, "calendar")) nav_rebuild();
    }
}

/* ---------------- 配对码浮层（无阴影） ---------------- */
static lv_obj_t *s_pair;
static void pair_code(const char *code)
{
    if (s_pair) { lv_obj_delete(s_pair); s_pair = NULL; }
    if (!code) return;
    if (kui_screen_is_off()) kui_screen_off(false);
    s_pair = kui_obj(lv_layer_top()); lv_obj_set_size(s_pair, KUI_W, KUI_H);
    lv_obj_set_style_bg_color(s_pair, T.bg, 0); lv_obj_set_style_bg_opa(s_pair, LV_OPA_COVER, 0);
    lv_obj_t *t = kui_label(s_pair, "配对码", &kobi_font_b14, T.on_surface_var); lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 62);
    char sp[16]; snprintf(sp, sizeof sp, "%.3s %.3s", code, code + 3);
    lv_obj_t *c = kui_label(s_pair, sp, &kobi_font_d46, T.on_surface); lv_obj_align(c, LV_ALIGN_CENTER, 0, 4);
    kui_user_activity();
}
static void clients_changed(int n) { hal_mdns_set_paired(n > 0); }
static void paired(const char *name) { char b[64]; snprintf(b, sizeof b, "已配对 %s", name && *name ? name : "手机"); kui_toast(b); }

/* ---------------- 状态与信息 ---------------- */
static char s_cur_expr[16] = "calm";
void kapi_dev_expr(const char *e) { snprintf(s_cur_expr, sizeof s_cur_expr, "%s", e); }
const char *kapi_dev_cur_expr(void) { return s_cur_expr; }
static void info(cJSON *o)
{
    hal_devinfo_t d; hal_device_info(&d); hal_storage_t s; hal_storage_info(&s); hal_bootinfo_t b; hal_boot_info(&b);
    char sn[16]; const char *m = d.mac; size_t ml = strlen(m);
    snprintf(sn, sizeof sn, "KB-%c%c%c%c%c%c", ml >= 8 ? m[ml - 8] : '0', ml >= 7 ? m[ml - 7] : '0', ml >= 5 ? m[ml - 5] : '0', ml >= 4 ? m[ml - 4] : '0', ml >= 2 ? m[ml - 2] : '0', ml >= 1 ? m[ml - 1] : '0');
    cJSON_AddStringToObject(o, "fw", KOBI_FW_VERSION); cJSON_AddStringToObject(o, "board", KOBI_BOARD_ID); cJSON_AddStringToObject(o, "model", "Kobi One");
    cJSON_AddStringToObject(o, "sn", sn); cJSON_AddStringToObject(o, "name", g_set.kobi_name); cJSON_AddStringToObject(o, "idf", d.idf);
    cJSON_AddNumberToObject(o, "uptime", (double)(lv_tick_get() / 1000)); cJSON_AddStringToObject(o, "bootReason", hal_reset_reason_text(b.reset_reason)); cJSON_AddBoolToObject(o, "safeMode", b.safe_mode);
    cJSON *h = cJSON_AddObjectToObject(o, "heap"); cJSON_AddNumberToObject(h, "internalFree", d.sram_free); cJSON_AddNumberToObject(h, "psramFree", d.psram_free);
    cJSON *st = cJSON_AddObjectToObject(o, "storage"); cJSON_AddNumberToObject(st, "total", s.data_total); cJSON_AddNumberToObject(st, "used", s.data_used); cJSON_AddNumberToObject(st, "free", s.data_total - s.data_used);
    extern void kapi_dev_wifi_current(cJSON *o); kapi_dev_wifi_current(cJSON_AddObjectToObject(o, "wifi"));
    cJSON *bt = cJSON_AddObjectToObject(o, "bt"); cJSON_AddBoolToObject(bt, "on", hal_ble_enabled());
    cJSON *ap = cJSON_AddObjectToObject(o, "app"); cJSON_AddNumberToObject(ap, "partition", s.app_part); cJSON_AddNumberToObject(ap, "size", s.app_size);
}
void kapi_dev_wifi_current(cJSON *c)
{
    char ssid[40] = ""; hal_wifi_state_t ws = hal_wifi_state(ssid, sizeof ssid);
    const char *st = !hal_wifi_enabled() ? "off" : ws == HAL_WIFI_CONNECTED ? "connected" : ws == HAL_WIFI_CONNECTING ? "connecting" : "idle";
    cJSON_AddStringToObject(c, "state", st);
    if (ws == HAL_WIFI_CONNECTED) { char ip[20]; hal_ip_str(ip, sizeof ip); cJSON_AddStringToObject(c, "ssid", ssid); cJSON_AddNumberToObject(c, "rssi", hal_wifi_rssi()); cJSON_AddStringToObject(c, "ip", ip); }
    else { cJSON_AddNullToObject(c, "ssid"); cJSON_AddNullToObject(c, "rssi"); cJSON_AddNullToObject(c, "ip"); }
}
extern bool kvui_busy_state(int *st);
static const char *s_ring_id;
static void status(cJSON *o)
{
    cJSON_AddTrueToObject(o, "online");
    cJSON *b = cJSON_AddObjectToObject(o, "battery"); cJSON_AddNullToObject(b, "pct"); cJSON_AddNullToObject(b, "charging");   /* 开发板没有电量计：不编造 */
    cJSON *c = cJSON_AddObjectToObject(o, "conn"); cJSON *w = cJSON_CreateObject(); kapi_dev_wifi_current(w);
    cJSON_AddStringToObject(c, "wifi", cJSON_GetObjectItem(w, "state")->valuestring);
    cJSON_AddItemToObject(c, "ssid", cJSON_Duplicate(cJSON_GetObjectItem(w, "ssid"), true)); cJSON_AddItemToObject(c, "rssi", cJSON_Duplicate(cJSON_GetObjectItem(w, "rssi"), true)); cJSON_AddItemToObject(c, "ip", cJSON_Duplicate(cJSON_GetObjectItem(w, "ip"), true));
    cJSON_Delete(w);
    cJSON_AddStringToObject(o, "expression", s_cur_expr);
    extern bool kapi_dev_aod_on(void);
    cJSON_AddStringToObject(o, "screen", kui_screen_is_off() ? (kapi_dev_aod_on() ? "aod" : "off") : "on");
    cJSON_AddStringToObject(o, "page", nav_top_id());
    int vs = 0; kvui_busy_state(&vs); static const char *VS[] = {"idle", "connecting", "listening", "thinking", "speaking", "idle"};
    cJSON_AddStringToObject(o, "voice", VS[vs >= 0 && vs < 6 ? vs : 0]);
    if (s_ring_id) cJSON_AddStringToObject(o, "alarmRinging", s_ring_id); else cJSON_AddNullToObject(o, "alarmRinging");
    cJSON_AddNumberToObject(o, "time", (double)time(NULL));
}
static void storage(cJSON *o)
{
    hal_storage_t s; hal_storage_info(&s);
    cJSON_AddNumberToObject(o, "total", s.data_total); cJSON_AddNumberToObject(o, "used", s.data_used); cJSON_AddNumberToObject(o, "free", s.data_total - s.data_used);
    cJSON_AddBoolToObject(o, "readonly", hal_data_readonly());
    cJSON *p = cJSON_AddObjectToObject(o, "parts"); char pth[128]; long n, c = 0, m = 0;
    kui_data_path(pth, sizeof pth, "notes.json"); n = kfs_size(pth); cJSON_AddNumberToObject(p, "notes", n > 0 ? n : 0);
    kui_data_path(pth, sizeof pth, "arts.json"); n = kfs_size(pth); cJSON_AddNumberToObject(p, "arts", n > 0 ? n : 0);
    kui_data_path(pth, sizeof pth, "chats/index.json"); n = kfs_size(pth); c = n > 0 ? n : 0;
    for (int i = 0; i < g_chats.n; i++) { char f[40]; snprintf(f, sizeof f, "chats/s%u.json", (unsigned)g_chats.s[i]->id); kui_data_path(pth, sizeof pth, f); n = kfs_size(pth); if (n > 0) c += n; }
    cJSON_AddNumberToObject(p, "chats", c);
    const char *MF[] = {"stars.json", "dreams.json", "ltm.json"}; for (int i = 0; i < 3; i++) { kui_data_path(pth, sizeof pth, MF[i]); n = kfs_size(pth); if (n > 0) m += n; }
    cJSON_AddNumberToObject(p, "memory", m);
    double other = (double)s.data_used - c - m; cJSON_AddNumberToObject(p, "other", other > 0 ? other : 0);
}

/* ---------------- Wi-Fi / 蓝牙 ---------------- */
static cJSON *s_scan; static bool s_scanning; static int64_t s_scan_ts;
static void wifi_get(cJSON *o)
{
    cJSON_AddBoolToObject(o, "on", hal_wifi_enabled());
    kapi_dev_wifi_current(cJSON_AddObjectToObject(o, "current"));
    char ss[5][33]; int n = hal_wifi_saved(ss, 5); cJSON *a = cJSON_AddArrayToObject(o, "saved"); for (int i = 0; i < n; i++) cJSON_AddItemToArray(a, cJSON_CreateString(ss[i]));
}
static void wifi_on(bool on) { g_set.wifi_on = on; kui_settings_save(); hal_wifi_enable(on); }
static void scan_cb(const hal_ap_t *aps, int n, void *ud)
{
    (void)ud; cJSON_Delete(s_scan); s_scan = cJSON_CreateArray(); s_scanning = false; s_scan_ts = now_s();
    for (int i = 0; i < n && i < 20; i++) { cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "ssid", aps[i].ssid); cJSON_AddNumberToObject(x, "rssi", aps[i].rssi); cJSON_AddBoolToObject(x, "secure", aps[i].secure); cJSON_AddItemToArray(s_scan, x); }
    cJSON *e = cJSON_CreateObject(); extern void kapi_dev_scan_get(cJSON *o); kapi_dev_scan_get(e); kapi_emit("wifi.scan", e);
}
static void scan_start(void) { if (!s_scanning) { s_scanning = true; hal_wifi_scan_async(scan_cb, NULL); } }
void kapi_dev_scan_get(cJSON *o)
{
    cJSON_AddBoolToObject(o, "scanning", s_scanning);
    if (s_scan_ts) cJSON_AddNumberToObject(o, "ts", (double)s_scan_ts); else cJSON_AddNullToObject(o, "ts");
    cJSON_AddItemToObject(o, "items", s_scan ? cJSON_Duplicate(s_scan, true) : cJSON_CreateArray());
}
static void conn_cb(bool ok, const char *msg, void *ud) { (void)ok; (void)msg; (void)ud; cJSON *c = cJSON_CreateObject(); kapi_dev_wifi_current(c); kapi_emit("wifi.changed", c); }
static void wifi_conn(const char *ssid, const char *pass) { hal_wifi_connect_async(ssid, pass, conn_cb, NULL); }
static bool wifi_forget(const char *ssid) { char ss[5][33]; int n = hal_wifi_saved(ss, 5); for (int i = 0; i < n; i++) if (!strcmp(ss[i], ssid)) { hal_wifi_forget(ssid); return true; } return false; }
static void bt_get(cJSON *o)
{
    cJSON_AddBoolToObject(o, "on", hal_ble_enabled()); cJSON *a = cJSON_AddArrayToObject(o, "bonded");
    char ad[8][18]; int n = hal_ble_bonded(ad, 8); for (int i = 0; i < n; i++) { cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "name", ""); cJSON_AddStringToObject(x, "addr", ad[i]); cJSON_AddItemToArray(a, x); }
}
static bool bt_unbond(const char *addr) { char ad[8][18]; int n = hal_ble_bonded(ad, 8); for (int i = 0; i < n; i++) if (!strcasecmp(ad[i], addr)) { hal_ble_unpair(ad[i], 0); return true; } return false; }

/* ---------------- Kobi ---------------- */
static void emote(const char *e, int ms)
{
    if (!KOBI) return;
    if (kui_screen_is_off()) kui_screen_off(false);
    const char *x = !strcmp(e, "confused") ? "puzzled" : e;
    if (!strcmp(x, "sleepy") || !strcmp(x, "calm")) kobi_expr(KOBI, x, ms); else kobi_emote(KOBI, x, ms);
    kapi_dev_expr(e);
    cJSON *d = cJSON_CreateObject(); cJSON_AddStringToObject(d, "expression", e); kapi_emit("status", d);
}
/* r4.0 日程到点提醒的「表情」一路（sched.remindWay = both / face） */
void kapi_dev_remind_face(void) { emote("surprised", 2500); }
static lv_timer_t *s_prev_t;
static void prev_end(lv_timer_t *t) { (void)t; s_prev_t = NULL; if (KOBI) kobi_set_deco(KOBI, -2); }
static void preview(int d)
{
    if (!KOBI) return;
    kobi_set_deco(KOBI, d - 1);
    if (s_prev_t) lv_timer_delete(s_prev_t);
    s_prev_t = lv_timer_create(prev_end, 3000, NULL); lv_timer_set_repeat_count(s_prev_t, 1);
}

/* ---------------- 闹钟响铃（Kobi 表情 + 提示音，点屏停止，最长 60 秒） ---------------- */
static lv_obj_t *s_ring; static lv_timer_t *s_ring_t; static int s_ring_n; static char s_ring_buf[16];
static void ring_stop(void)
{
    if (s_ring_t) { lv_timer_delete(s_ring_t); s_ring_t = NULL; }
    if (s_ring) { lv_obj_delete(s_ring); s_ring = NULL; }
    if (s_ring_id) { cJSON *d = cJSON_CreateObject(); cJSON_AddStringToObject(d, "id", s_ring_id); kapi_emit("alarm.stop", d); }
    s_ring_id = NULL;
    if (KOBI) kobi_set_base(KOBI, KAPI_EXPR5[g_ext.expression]);
}
static void ring_click(lv_event_t *e) { (void)e; ring_stop(); }
static void ring_tick(lv_timer_t *t)
{
    (void)t;
    if (++s_ring_n > 30) { ring_stop(); return; }
    hal_beep();
    if (KOBI && s_ring_n % 3 == 1) kobi_emote(KOBI, s_ring_n % 2 ? "surprised" : "happy", 1200);
    kui_user_activity();
}
static void alarm_ring(const char *id, const char *label, const char *hhmm)
{
    if (kapi_dnd_now() && !g_set.dnd_alarm) return;
    ring_stop();
    snprintf(s_ring_buf, sizeof s_ring_buf, "%s", id); s_ring_id = s_ring_buf;
    if (kui_screen_is_off()) kui_screen_off(false);
    if (strcmp(nav_top_id(), "desktop")) nav_home();
    s_ring = kui_obj(lv_layer_top()); lv_obj_set_size(s_ring, KUI_W, 64); lv_obj_set_pos(s_ring, 0, 0);
    lv_obj_set_style_bg_color(s_ring, T.sc_high, 0); lv_obj_set_style_bg_opa(s_ring, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_ring, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_event_cb(s_ring, ring_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ic = kui_icon(s_ring, "bell", 22, T.primary); lv_obj_set_pos(ic, 16, 21);
    lv_obj_t *tm = kui_label(s_ring, hhmm, &kobi_font_d24, T.on_surface); lv_obj_set_pos(tm, 48, 18);
    lv_obj_t *lb = kui_label(s_ring, label && *label ? label : "闹钟", &kobi_font_b14, T.on_surface_var); lv_obj_set_pos(lb, 124, 23);
    lv_label_set_long_mode(lb, LV_LABEL_LONG_DOT); lv_obj_set_width(lb, 150);
    s_ring_n = 0; ring_tick(NULL);
    s_ring_t = lv_timer_create(ring_tick, 2000, NULL);
}
static bool alarm_stop(void) { bool r = s_ring_id != NULL; ring_stop(); return r; }

/* ---------------- 通知 ---------------- */
extern void notif_add2(const char *icon, const char *title, const char *text, const char *page, int param);
static bool notify(const char *app, const char *title, const char *text, bool banner)
{
    (void)app;
    if (banner) kui_notify(NK_INFO, "bell", title, text, NULL, 0); else notif_add2("bell", title, text, NULL, 0);
    return banner;
}

/* ---------------- 天气 ---------------- */
extern bool weather_snapshot(wx_data_t *w, time_t *fetched);
extern void weather_refresh_now(void);
static void weather_get(cJSON *o)
{
    wx_data_t w; time_t f = 0;
    if (!weather_snapshot(&w, &f) || !f) { cJSON_AddNullToObject(o, "fetchedAt"); return; }
    cJSON_AddNumberToObject(o, "fetchedAt", (double)f); cJSON_AddBoolToObject(o, "stale", !wx_cache_valid(f, time(NULL)));
    cJSON_AddBoolToObject(o, "simulated", w.simulated);
    cJSON_AddNumberToObject(o, "temp", w.temp); cJSON_AddNumberToObject(o, "code", w.code); cJSON_AddStringToObject(o, "text", wx_text(w.code));
    cJSON_AddNumberToObject(o, "todayMin", w.today_min); cJSON_AddNumberToObject(o, "todayMax", w.today_max);
    cJSON *hs = cJSON_AddArrayToObject(o, "hours"); for (int i = 0; i < w.n_hours; i++) { cJSON *h = cJSON_CreateObject(); cJSON_AddNumberToObject(h, "hour", w.hours[i].hour); cJSON_AddNumberToObject(h, "temp", w.hours[i].temp); cJSON_AddNumberToObject(h, "code", w.hours[i].code); cJSON_AddNumberToObject(h, "prob", w.hours[i].prob); cJSON_AddItemToArray(hs, h); }
    cJSON *ds = cJSON_AddArrayToObject(o, "days"); for (int i = 0; i < w.n_days; i++) { cJSON *d = cJSON_CreateObject(); cJSON_AddNumberToObject(d, "wday", w.days[i].wday); cJSON_AddNumberToObject(d, "min", w.days[i].tmin); cJSON_AddNumberToObject(d, "max", w.days[i].tmax); cJSON_AddNumberToObject(d, "code", w.days[i].code); cJSON_AddItemToArray(ds, d); }
}
static void weather_search(const char *q, cJSON *items)   /* HTTP 任务里调用（真机）；模拟器没网返回空 */
{
    char url[300]; wx_build_geocode_url(url, sizeof url, q); int st = 0;
    char *b = hal_http_get_sync(url, &st); if (!b) return;
    wx_place_t pl[8]; int n = st == 200 ? wx_parse_geocode(b, pl, 8) : 0; free(b);
    for (int i = 0; i < n; i++) { cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "name", pl[i].name); cJSON_AddStringToObject(x, "admin", pl[i].admin); cJSON_AddStringToObject(x, "country", pl[i].country); cJSON_AddNumberToObject(x, "lat", pl[i].lat); cJSON_AddNumberToObject(x, "lon", pl[i].lon); cJSON_AddItemToArray(items, x); }
}

/* ---------------- 自检 / 维护 ---------------- */
extern int selftest_api_start(void);
extern void selftest_api_get(cJSON *o);
static void coredump(cJSON *o) { hal_bootinfo_t b; hal_boot_info(&b); cJSON_AddBoolToObject(o, "present", b.coredump); if (b.coredump) cJSON_AddStringToObject(o, "reason", hal_reset_reason_text(b.reset_reason)); }
static void reboot_cb(lv_timer_t *t) { (void)t; hal_restart(); }
static void reboot(int ms) { lv_timer_t *t = lv_timer_create(reboot_cb, (uint32_t)ms, NULL); lv_timer_set_repeat_count(t, 1); }
static void factory_cb(lv_timer_t *t) { (void)t; hal_factory_reset(); }
static void factory(void) { lv_timer_t *t = lv_timer_create(factory_cb, 600, NULL); lv_timer_set_repeat_count(t, 1); }

/* ---------------- AI：连通测试、星星提炼、白日梦（用户自己的 Key 直连；没配置不生成，不编造） ---------------- */
static cJSON *s_test; static bool s_test_run;
static void test_steps(const char *tg, const char *const *st, const char *d)
{
    cJSON_Delete(s_test); s_test = cJSON_CreateObject();
    cJSON_AddBoolToObject(s_test, "running", s_test_run); cJSON_AddStringToObject(s_test, "target", tg);
    bool fail = false; for (int i = 0; i < 3; i++) if (!strcmp(st[i], "fail")) fail = true;
    if (s_test_run) cJSON_AddNullToObject(s_test, "ok"); else cJSON_AddBoolToObject(s_test, "ok", !fail);
    static const char *const CN[] = {"联网", "服务鉴权", "模型存在"}, *const VN[] = {"联网", "语音识别", "语音合成"};
    cJSON *a = cJSON_AddArrayToObject(s_test, "steps");
    for (int i = 0; i < 3; i++) { cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "n", !strcmp(tg, "voice") ? VN[i] : CN[i]); cJSON_AddStringToObject(x, "s", st[i]); cJSON_AddStringToObject(x, "d", !strcmp(st[i], "fail") && d ? d : ""); cJSON_AddItemToArray(a, x); }
}
static void test_done(const char *tg, const char *const *st, const char *d) { s_test_run = false; test_steps(tg, st, d); kapi_emit("ai.test", cJSON_Duplicate(s_test, true)); }
static char *s_tbuf; static size_t s_tlen;
static void chat_test_cb(const char *delta, bool done, int err, void *ud)
{
    (void)ud; (void)delta;
    if (!done) return;
    const char *P[] = {"pass", "pass", "pass"};
    if (err && err != AE_CUT) {
        if (err == AE_NET || err == AE_TIMEOUT) { P[0] = "fail"; P[1] = "skip"; P[2] = "skip"; }
        else if (err == AE_AUTH) { P[1] = "fail"; P[2] = "skip"; }
        else P[2] = "fail";
    }
    test_done("chat", P, err ? ai_err_text((ai_err_t)err) : NULL);
}
extern bool kvui_test_start(void (*done)(bool ok, const char *why));
static void voice_test_done(bool ok, const char *why) { const char *P[] = {"pass", ok ? "pass" : "fail", ok ? "pass" : "skip"}; test_done("voice", P, why); }
static int ai_test_start(const char *tg)
{
    if (s_test_run) return 409;
    s_test_run = true; const char *R[] = {"run", "wait", "wait"}; test_steps(tg, R, NULL);
    if (!strcmp(tg, "voice")) { if (!kvui_test_start(voice_test_done)) { s_test_run = false; return 409; } return 0; }
    hal_ai_cfg_t c; if (!kui_ai_cfg(&c)) { s_test_run = false; return 409; }
    char *m = ai_build_messages(g_set.kobi_name, (const char *const[]){"回复一个字：好"}, (const int[]){0}, 1);
    hal_ai_chat_async(&c, m, 8, chat_test_cb, NULL); free(m); memset(&c, 0, sizeof c);
    return 0;
}
static void ai_test_get(cJSON *o)
{
    if (!s_test) { cJSON_AddFalseToObject(o, "running"); cJSON_AddNullToObject(o, "target"); cJSON_AddNullToObject(o, "ok"); cJSON_AddArrayToObject(o, "steps"); return; }
    cJSON *it; cJSON_ArrayForEach(it, s_test) cJSON_AddItemToObject(o, it->string, cJSON_Duplicate(it, true));
}

/* 生成任务：一次只跑一个 */
typedef enum { GEN_NONE, GEN_STAR, GEN_DREAM } gen_t;
static gen_t s_gen; static char *s_gbuf; static size_t s_glen, s_gcap; static char s_gsrc[24], s_gtitle[64];
static const char *lang_name(void) { return g_set.ui_lang == 1 ? "English" : "简体中文"; }
static char *strip_fence(char *s)
{
    char *a = strchr(s, s_gen == GEN_STAR ? '[' : '{'), *b = strrchr(s, s_gen == GEN_STAR ? ']' : '}');
    if (!a || !b || b < a) return NULL; b[1] = 0; return a;
}
static void gen_cb(const char *delta, bool done, int err, void *ud)
{
    (void)ud;
    if (delta) { size_t n = strlen(delta); if (s_glen + n + 1 > s_gcap) { s_gcap = (s_glen + n + 1) * 2; s_gbuf = realloc(s_gbuf, s_gcap); } memcpy(s_gbuf + s_glen, delta, n); s_glen += n; s_gbuf[s_glen] = 0; }
    if (!done) return;
    gen_t g = s_gen; s_gen = GEN_NONE;
    char *j = (!err && s_gbuf) ? strip_fence(s_gbuf) : NULL; cJSON *o = j ? cJSON_Parse(j) : NULL;   /* 解析失败直接丢弃，不重试编造 */
    if (g == GEN_STAR && cJSON_IsArray(o)) {
        cJSON *x; int k = 0;
        cJSON_ArrayForEach(x, o) {
            if (k++ >= 2) break;
            const cJSON *w = cJSON_GetObjectItem(x, "what"), *s = cJSON_GetObjectItem(x, "summary"), *f = cJSON_GetObjectItem(x, "fun_bit"), *im = cJSON_GetObjectItem(x, "importance");
            if (cJSON_IsString(w) && cJSON_IsString(s)) kapi_star_add(w->valuestring, s->valuestring, cJSON_IsString(f) ? f->valuestring : NULL, cJSON_IsNumber(im) ? im->valueint : 1, s_gtitle, s_gsrc, "pending");
        }
    } else if (g == GEN_DREAM && cJSON_IsObject(o)) {
        const cJSON *t = cJSON_GetObjectItem(o, "title"), *b = cJSON_GetObjectItem(o, "body"), *i = cJSON_GetObjectItem(o, "inspired_by"), *m = cJSON_GetObjectItem(o, "mood");
        if (cJSON_IsString(t) && cJSON_IsString(b) && kapi_dream_add(t->valuestring, b->valuestring, cJSON_IsString(i) ? i->valuestring : "", cJSON_IsString(m) ? m->valuestring : "happy", s_gsrc[0] ? s_gsrc : NULL))
            kui_notify(NK_INFO, "moon", "Kobi 做了个白日梦", t->valuestring, NULL, 0);
    }
    cJSON_Delete(o); free(s_gbuf); s_gbuf = NULL; s_glen = s_gcap = 0;
}
static bool gen_send(gen_t g, const char *sys, const char *user, int max_tokens)
{
    hal_ai_cfg_t c; if (!kui_ai_cfg(&c)) return false;
    cJSON *a = cJSON_CreateArray(), *m;
    m = cJSON_CreateObject(); cJSON_AddStringToObject(m, "role", "system"); cJSON_AddStringToObject(m, "content", sys); cJSON_AddItemToArray(a, m);
    m = cJSON_CreateObject(); cJSON_AddStringToObject(m, "role", "user"); cJSON_AddStringToObject(m, "content", user); cJSON_AddItemToArray(a, m);
    char *js = cJSON_PrintUnformatted(a); cJSON_Delete(a);
    s_gen = g; free(s_gbuf); s_gbuf = NULL; s_glen = s_gcap = 0;
    hal_ai_chat_async(&c, js, max_tokens, gen_cb, NULL); free(js); memset(&c, 0, sizeof c);
    return true;
}
static cl_session_t *last_sess(void) { if (!g_chats.n) return NULL; cl_session_t *s = g_chats.s[0]; if (!s->loaded) kui_chat_sess_load(s); return s; }
static int memory_extract(void)
{
    hal_ai_cfg_t c; if (!kui_ai_cfg(&c)) return 409; memset(&c, 0, sizeof c);
    if (s_gen) return 1;
    cl_session_t *s = last_sess(); if (!s || s->n < 2) return 1;
    size_t cap = 6000; char *tr = malloc(cap); size_t n = 0; tr[0] = 0;
    for (int i = s->n > 24 ? s->n - 24 : 0; i < s->n && n < cap - 200; i++) n += snprintf(tr + n, cap - n, "%s：%.300s\n", s->m[i].ai ? "Kobi" : "主人", s->m[i].text ? s->m[i].text : "");
    cJSON *k = kapi_stars_kept(), *x; size_t en = 0; char *ex = malloc(2000); ex[0] = 0;
    cJSON_ArrayForEach(x, k) { const cJSON *w = cJSON_GetObjectItem(x, "what"); if (cJSON_IsString(w) && en < 1800) en += snprintf(ex + en, 2000 - en, "- %s\n", w->valuestring); }
    cJSON_Delete(k);
    char *sys = malloc(2600 + n);
    snprintf(sys, 2600 + n, "你是桌面小伙伴 Kobi 的记忆整理员。下面是 Kobi 和主人的一段对话，以及已有的共同记忆列表。\n"
        "只挑出值得长久记住的「共同经历」：一起完成的事、主人分享的重要计划或心情、给 Kobi 起的名字或外号、约定。\n"
        "不要挑：闲聊、事实问答、天气、一次性指令；不要包含密码、地址、电话、健康和财务细节。\n"
        "如果没有值得记住的，返回空数组。最多返回 2 条。\n用 %s 输出，严格返回 JSON：\n"
        "[{\"what\":\"≤40字，第二人称描述发生了什么\",\"summary\":\"≤30字，Kobi 的第一人称一句话，温暖、俏皮\",\"importance\":1-3,\"fun_bit\":\"可选，≤60字，当时的趣味片段\"}]\n"
        "importance：3=里程碑（第一次、名字、约定），2=重要计划或情绪，1=有趣的小事。\n已有记忆：\n%s", lang_name(), ex);
    snprintf(s_gsrc, sizeof s_gsrc, "c%u", (unsigned)s->id); snprintf(s_gtitle, sizeof s_gtitle, "%s", s->title);
    bool ok = gen_send(GEN_STAR, sys, tr, 600);
    free(sys); free(tr); free(ex);
    if (ok) { g_set.ltm_on = g_set.ltm_on; hal_kv_set_i32("x_lastext", (int32_t)time(NULL)); hal_kv_set_i32("x_extsess", (int32_t)(s->id * 1000 + s->n)); }
    return ok ? 0 : 409;
}
static int dream_generate(void)
{
    hal_ai_cfg_t c; if (!kui_ai_cfg(&c)) return 409; memset(&c, 0, sizeof c);
    if (s_gen) return 1;
    int64_t now = (int64_t)time(NULL); char topics[400] = ""; size_t n = 0; int k = 0;
    for (int i = 0; i < g_chats.n && k < 3; i++) if (g_chats.s[i]->ts > now - 3 * 86400 && g_chats.s[i]->title[0]) { n += snprintf(topics + n, sizeof topics - n, "%s%s", k ? "、" : "", g_chats.s[i]->title); k++; }
    if (!k) return 410;
    snprintf(s_gsrc, sizeof s_gsrc, "c%u", (unsigned)g_chats.s[0]->id);
    char sys[1400];
    snprintf(sys, sizeof sys, "你是 Kobi，一个住在桌面上、圆滚滚会弹的小家伙。根据主人最近聊过的话题，写一段你自己做的荒诞白日梦。\n"
        "要求：第一人称；80~160 字；把话题变成奇幻场景（例如聊过开发板 → 去电子元件王国旅行）；\n温柔、好笑、无害；不出现真实人名、地址或隐私；结尾留一个小小的温暖瞬间。\n"
        "用 %s 输出，严格返回 JSON：\n{\"title\":\"≤16字\",\"body\":\"正文\",\"inspired_by\":\"≤8字的话题短语\",\"mood\":\"calm|happy|curious|sleepy|shy\"}", lang_name());
    char user[480]; snprintf(user, sizeof user, "最近的话题：%s", topics);
    if (!gen_send(GEN_DREAM, sys, user, 400)) return 409;
    hal_kv_set_i32("x_lastdd", (int32_t)now);
    return 0;
}
/* 离开 AI 页：对话 ≥ 6 轮且这段还没提炼过 → 自动提炼（after_chat） */
void kapi_dev_after_chat(void)
{
    if (!g_ext.mem_auto || g_ext.mem_freq != 0 || !g_chats.n) return;
    cl_session_t *s = g_chats.s[0]; if (s->n < 12) return;
    if (hal_kv_get_i32("x_extsess", 0) / 1000 == (int32_t)s->id) return;
    memory_extract();
}
/* 每小时：定时提炼（daily/weekly）与白日梦频率 */
static void hourly(void)
{
    int64_t now = (int64_t)time(NULL);
    if (g_ext.mem_auto && g_ext.mem_freq) { int64_t last = hal_kv_get_i32("x_lastext", 0); if (now - last > (g_ext.mem_freq == 1 ? 86400 : 7 * 86400)) memory_extract(); }
    if (g_ext.dd_freq) {
        int64_t last = kapi_last_dream_ts(), l2 = hal_kv_get_i32("x_lastdd", 0); if (l2 > last) last = l2;
        if (now - last > (g_ext.dd_freq == 2 ? 86400 : 60 * 3600)) dream_generate();
    }
}

/* ---------------- 对话：星星作为记忆、人设提示词 ---------------- */
static cJSON *s_memc;
int kapi_dev_mem_add(const char **mem, int nm, int max)
{
    cJSON_Delete(s_memc); s_memc = kapi_stars_kept(); cJSON *x;
    cJSON_ArrayForEach(x, s_memc) { if (nm >= max) break; const cJSON *w = cJSON_GetObjectItem(x, "what"); if (cJSON_IsString(w) && *w->valuestring) mem[nm++] = w->valuestring; }
    return nm;
}
char *kapi_dev_persona(char *msgs)
{
    if (!msgs || !g_ext.persona[0]) return msgs;
    cJSON *a = cJSON_Parse(msgs); cJSON *m = cJSON_GetArrayItem(a, 0); cJSON *c = cJSON_GetObjectItem(m, "content"); cJSON *r = cJSON_GetObjectItem(m, "role");
    if (!cJSON_IsString(c) || !cJSON_IsString(r) || strcmp(r->valuestring, "system")) { cJSON_Delete(a); return msgs; }
    size_t n = strlen(c->valuestring) + strlen(g_ext.persona) + 64; char *t = malloc(n);
    snprintf(t, n, "%s\n\n主人设定的人设（优先遵守）：%s", c->valuestring, g_ext.persona);
    cJSON_SetValuestring(c, t); free(t);
    char *o = cJSON_PrintUnformatted(a); cJSON_Delete(a);
    if (!o) return msgs;
    free(msgs); return o;
}

#ifdef KOBI_SIM
/* 模拟器脚本用（审计 / 截图新界面状态）：kapi pair|unpair|ring|ringstop|aod|aodoff|clockfmt|clockdef */
void kapi_dev_debug(const char *w)
{
    if (!strcmp(w, "pair")) pair_code("668858");
    else if (!strcmp(w, "unpair")) pair_code(NULL);
    else if (!strcmp(w, "ring")) alarm_ring("a0", "喝水", "14:37");
    else if (!strcmp(w, "ringstop")) ring_stop();
    else if (!strcmp(w, "aod")) { g_ext.aod = true; kui_screen_off(true); }
    else if (!strcmp(w, "aodoff")) { kui_screen_off(false); g_ext.aod = false; }
    else if (!strcmp(w, "clockfmt")) { g_ext.hour12 = 1; g_ext.show_sec = true; }
    else if (!strcmp(w, "clockdef")) { g_ext.hour12 = 0; g_ext.show_sec = false; }
}
#endif
/* ---------------- 主机接口表 ---------------- */
static void sel_start_wrap(void) {}
static kapi_host_t HOST;
static lv_timer_t *s_tick;
static int s_hour_ctr;
static void tick(lv_timer_t *t) { (void)t; kapi_tick(); if (++s_hour_ctr >= 3600) { s_hour_ctr = 0; hourly(); } }
void kapi_dev_init(void)
{
    (void)sel_start_wrap;
    kapi_ext_load(&g_ext, kui_kv());
    { int from = kapi_migrate(&g_set, &g_ext, kui_kv()); if (from < KAPI_SCHEMA) LV_LOG_USER("kapi: NVS migrate schema %d -> %d (tz_idx=%d)", from, KAPI_SCHEMA, g_ext.tz_idx); }
    HOST = (kapi_host_t){
        .now = now_s, .localtime = lt,
#ifndef KOBI_SIM
        .random = rnd_hw,
#else
        .random = rnd,
#endif
        .kv = kui_kv(), .data_dir = hal_data_dir, .set = &g_set, .ext = &g_ext, .apply = apply, .show_pair_code = pair_code, .paired = paired,
        .info = info, .status = status, .storage = storage, .wifi_get = wifi_get, .wifi_set_on = wifi_on, .wifi_scan_start = scan_start, .wifi_scan_get = kapi_dev_scan_get,
        .wifi_connect = wifi_conn, .wifi_forget = wifi_forget, .bt_get = bt_get, .bt_unbond = bt_unbond, .emote = emote, .preview_deco = preview,
        .alarm_ring = alarm_ring, .alarm_stop = alarm_stop, .ai_test_start = ai_test_start, .ai_test_get = ai_test_get, .notify = notify,
        .weather_get = weather_get, .weather_refresh = weather_refresh_now, .weather_search = weather_search,
        .selftest_start = selftest_api_start, .selftest_get = selftest_api_get, .coredump = coredump, .reboot = reboot, .factory_reset = factory,
#ifndef KOBI_SIM
        .ota_begin = hal_ota_push_begin, .ota_write = hal_ota_push_write, .ota_commit = hal_ota_push_commit, .ota_abort = hal_ota_push_abort,
#endif
        .memory_extract = memory_extract, .dream_generate = dream_generate, .changed = changed, .clients_changed = clients_changed,
    };
    (void)rnd;
    kapi_init(&HOST);
    kapi_apply_tz();
    hal_time_ntp_enable(g_ext.ntp);   /* 开机按设置（time_init 已按 NVS 预先决定是否启动，这里与迁移/越界回默认后的值对齐） */
    s_font = g_ext.font_size;
    if (!s_tick) s_tick = lv_timer_create(tick, 1000, NULL);
}
