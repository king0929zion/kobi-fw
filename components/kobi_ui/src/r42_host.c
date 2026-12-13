/* r4.2 设备宿主：把 kenv（温湿度）、kbub（气泡调度）、ktools（界面类工具）接到真机 / 模拟器。
 * 只在 UI 线程运行。采样与写盘避开拖动与转场（不阻塞跟手）。 */
#include "kui.h"
#include "kapi.h"
#include "kenv.h"
#include "kbub.h"
#include "ktools.h"
#include "cJSON.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

extern void bubble_ui_show(const kb_item_t *it);
extern void bubble_ui_hide(const char *id, int how);
extern bool desk_touch_down(void);
extern void env_page_refresh(void);
extern const char *tools_voice_cmd(int kind, bool start, int minutes);
extern void tools_status_json(int kind, cJSON *o);
extern bool kvui_ready(void);

static uint32_t s_boot_ms;
static uint32_t up_s(void) { return (kui_ms() - s_boot_ms) / 1000; }
static int64_t now_s(void) { return hal_unix_now(); }
static int bl(void) { return g_set.brightness; }

/* ---------------- 温湿度 ---------------- */
static void env_alert(const char *t) { kbub_post(KB_SRC_ENV, t, 10, false, "env", NULL, 0); }
static int64_t s_env_ev;
static void env_changed(void)
{
    env_page_refresh();
    int64_t n = now_s();
    if (n - s_env_ev >= 600 || kenv_state() == KENV_MISSING) {   /* env.update：10 分钟一次或状态变化 */
        static int last_st = -1;
        if (n - s_env_ev < 600 && last_st == (int)kenv_state()) return;
        last_st = (int)kenv_state(); s_env_ev = n;
        cJSON *e = kenv_json(), *d = cJSON_CreateObject();
        cJSON_AddItemToObject(d, "tempC", cJSON_Duplicate(cJSON_GetObjectItem(e, "tempC"), false));
        cJSON_AddItemToObject(d, "rh", cJSON_Duplicate(cJSON_GetObjectItem(e, "rh"), false));
        cJSON *c = cJSON_GetObjectItem(cJSON_GetObjectItem(e, "comfort"), "level");
        cJSON_AddItemToObject(d, "comfort", c ? cJSON_Duplicate(c, false) : cJSON_CreateNull());
        cJSON_AddItemToObject(d, "state", cJSON_Duplicate(cJSON_GetObjectItem(e, "state"), false));
        cJSON_Delete(e); kapi_emit("env.update", d);
    }
}

/* ---------------- 气泡 ---------------- */
static int quiet(void)
{
    if (kapi_dnd_now()) return KB_Q_DND;
    { struct tm t; hal_time_now(&t); if (kapi_in_window(g_ext.night_from, g_ext.night_to, t.tm_hour * 60 + t.tm_min)) return KB_Q_NIGHT; }
    if (kui_screen_is_off()) return KB_Q_SCREEN_OFF;
    const char *top = nav_top_id(); if (!top || strcmp(top, "desktop")) return KB_Q_NOT_DESK;
    if (up_s() < 10) return KB_Q_BOOT;
    if (nav_desk_active() || desk_touch_down() || kui_keyboard_is_open()) return KB_Q_BUSY_UI;
    return KB_Q_NONE;
}
static void bub_event(const char *type, const kb_item_t *it, const char *how)
{
    cJSON *d = cJSON_CreateObject(); cJSON_AddStringToObject(d, "id", it->id);
    if (!strcmp(type, "bubble.shown")) { cJSON_AddStringToObject(d, "text", it->text); cJSON_AddStringToObject(d, "source", kbub_src_name(it->src)); cJSON_AddNumberToObject(d, "ttl", it->ttl); }
    else cJSON_AddStringToObject(d, "how", how ? how : "expired");
    kapi_emit(type, d);
}
static uint32_t brand(void) { return hal_rand(); }

/* 日程软提示：今天、不重复、开始前 10 分钟（真正到点的提醒仍走横幅 / 响铃） */
static void sched_source(void)
{
    cJSON *r = NULL; if (kapi_internal("GET", "/api/v1/calendar", NULL, NULL, &r) != 200) { cJSON_Delete(r); return; }
    time_t n = (time_t)now_s(); struct tm t; localtime_r(&n, &t); char today[12]; strftime(today, sizeof today, "%Y-%m-%d", &t);
    int nowm = t.tm_hour * 60 + t.tm_min; cJSON *it;
    cJSON_ArrayForEach(it, cJSON_GetObjectItem(r, "items")) {
        const char *d = cJSON_GetStringValue(cJSON_GetObjectItem(it, "date")), *tm = cJSON_GetStringValue(cJSON_GetObjectItem(it, "time")), *ti = cJSON_GetStringValue(cJSON_GetObjectItem(it, "title"));
        int m; if (!d || strcmp(d, today) || !tm || !kapi_hhmm(tm, &m) || !ti) continue;
        if (m - nowm == 10) { char b[160]; snprintf(b, sizeof b, "10 分钟后：%s", ti); kbub_post(KB_SRC_SCHED, b, 10, true, "calendar", NULL, 0); }
    }
    cJSON_Delete(r);
}
/* 天气：每天早上 6–10 点第一次在桌面时，有明显降雨或高温才说 */
static int s_wx_day = -1;
static void weather_source(void)
{
    struct tm t; hal_time_now(&t);
    if (t.tm_hour < 6 || t.tm_hour >= 10 || s_wx_day == t.tm_yday || quiet()) return;
    cJSON *r = NULL; if (kapi_internal("GET", "/api/v1/weather", NULL, NULL, &r) != 200 || cJSON_IsNull(cJSON_GetObjectItem(r, "fetchedAt"))) { cJSON_Delete(r); return; }
    s_wx_day = t.tm_yday;
    int best = -1, bh = 0; cJSON *h;
    cJSON_ArrayForEach(h, cJSON_GetObjectItem(r, "hours")) { int p = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(h, "prob")); if (p > best) { best = p; bh = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(h, "hour")); } }
    double mx = cJSON_GetNumberValue(cJSON_GetObjectItem(r, "todayMax"));
    char b[120] = "";
    if (best >= 60) snprintf(b, sizeof b, "%02d 点前后可能下雨，出门带伞", bh);
    else if (mx >= 33) snprintf(b, sizeof b, "今天最高 %.0f°，注意防暑", mx);
    if (b[0]) kbub_post(KB_SRC_WEATHER, b, 10, false, "weather", NULL, 0);
    cJSON_Delete(r);
}
/* AI 小念头：只在 AI 已配置时生成；结果不合格（空、超长、含链接或换行）丢弃，绝不用模板编造 */
static uint32_t s_th_req; static char s_th[256]; static bool s_th_run;
static void th_cb(const char *delta, bool done, int err, void *ud)
{
    (void)ud;
    if (delta && strlen(s_th) + strlen(delta) < sizeof s_th - 1) strcat(s_th, delta);
    if (!done) return;
    s_th_run = false;
    if (err) return;
    const char *v = s_th; bool pend; const char *e = ai_strip_emo(s_th, &v, &pend); (void)e;
    char out[200]; snprintf(out, sizeof out, "%s", v);
    size_t n = strlen(out); while (n && (out[n - 1] == ' ' || out[n - 1] == '\n')) out[--n] = 0;
    if (!n || strstr(out, "http") || strchr(out, '\n')) return;
    size_t ch = 0; for (const char *p = out; *p; p++) if (((unsigned char)*p & 0xC0) != 0x80) ch++;
    if (ch > 30) return;
    kbub_post(KB_SRC_THOUGHT, out, 8, false, NULL, NULL, 0);
}
static void thought_source(void)
{
    if (s_th_run || !kbub_thought_due() || hal_wifi_state(NULL, 0) != HAL_WIFI_CONNECTED) return;
    hal_ai_cfg_t c; if (!kui_ai_cfg(&c)) return;   /* 未配置：不生成 */
    kbub_thought_mark();
    struct tm t; hal_time_now(&t); float tc = 0, rh = 0; bool env = kenv_now(&tc, &rh);
    char ctx[160]; int l = snprintf(ctx, sizeof ctx, "现在 %02d:%02d。", t.tm_hour, t.tm_min);
    if (env) snprintf(ctx + l, sizeof ctx - l, "室内 %.0f°、湿度 %.0f%%。", tc, rh);
    cJSON *m = cJSON_CreateArray(), *s = cJSON_CreateObject(), *u = cJSON_CreateObject();
    char sys[400]; snprintf(sys, sizeof sys, "你是桌面小伙伴 %s。用一句不超过 24 个字的中文说一个轻松的小念头或贴心提醒，不要编造你不知道的事实（天气、新闻、日程都不要提，除非下面给了），不要表情符号、不要引号。", g_set.kobi_name);
    cJSON_AddStringToObject(s, "role", "system"); cJSON_AddStringToObject(s, "content", sys); cJSON_AddItemToArray(m, s);
    cJSON_AddStringToObject(u, "role", "user"); cJSON_AddStringToObject(u, "content", ctx); cJSON_AddItemToArray(m, u);
    char *mj = cJSON_PrintUnformatted(m); cJSON_Delete(m);
    s_th[0] = 0; s_th_run = true; s_th_req = hal_ai_chat_async(&c, mj, 64, th_cb, NULL);
    memset(&c, 0, sizeof c); free(mj);
}

/* ---------------- 界面类工具 ---------------- */
static bool ui_tool(const char *n, const cJSON *a, cJSON *out)
{
    if (!strcmp(n, "timer_start") || !strcmp(n, "timer_stop") || !strcmp(n, "pomo_start") || !strcmp(n, "pomo_stop")) {
        int kind = n[0] == 't' ? 1 : 0; bool start = strstr(n, "start") != NULL; int min = 0;
        const cJSON *mi = cJSON_GetObjectItem(a, "minutes"), *se = cJSON_GetObjectItem(a, "seconds");
        if (cJSON_IsNumber(mi)) min = mi->valueint; else if (cJSON_IsNumber(se)) min = (se->valueint + 59) / 60;
        const char *r = tools_voice_cmd(kind, start, min);
        cJSON_AddTrueToObject(out, "ok"); cJSON_AddStringToObject(out, "state", r); tools_status_json(kind, out); return true;
    }
    if (!strcmp(n, "timer_status") || !strcmp(n, "pomo_status")) { tools_status_json(n[0] == 't' ? 1 : 0, out); cJSON_AddTrueToObject(out, "ok"); return true; }
    if (!strcmp(n, "dev_open_page")) {
        const char *p = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(a, "page"));
        const kui_page_def_t *pg = ktools_dev_page_label(p) ? kui_page_find(p) : NULL;
        if (!pg) { cJSON_AddStringToObject(out, "error", "not_found"); return false; }
        const char *top = nav_top_id();
        /* No remote dismissal of active AI/voice, editors, or settings. Never leave a
         * recording or live canvas implicitly, even once the user approved the destination. */
        bool safe = !strcmp(top, "desktop") || !strcmp(top, "apps") ||
            (ktools_dev_page_label(top) && strcmp(top, "vmemo") && strcmp(top, "draw") && strcmp(top, "maze"));
        if ((!safe && strcmp(top, p)) || !nav_try_go_public(pg)) {
            cJSON_AddStringToObject(out, "error", "navigation_busy");
            cJSON_AddStringToObject(out, "message", "请返回桌面或应用列表后重试");
            return false;
        }
        cJSON_AddTrueToObject(out, "ok"); cJSON_AddStringToObject(out, "page", p); return true;
    }
    if (!strcmp(n, "open_page")) {
        const char *p = cJSON_GetStringValue(cJSON_GetObjectItem(a, "page")); const kui_page_def_t *pg = p ? kui_page_find(p) : NULL;
        if (!pg) { cJSON_AddFalseToObject(out, "ok"); cJSON_AddStringToObject(out, "error", "not_found"); return false; }
        extern void ai_voice_defer_page(const kui_page_def_t *pg);
        const char *top = nav_top_id();
        if (top && !strcmp(top, "ai")) ai_voice_defer_page(pg);   /* AI 页上：等这一轮说完再打开（与 r4 语音 open_page 一致） */
        else nav_go(pg, NULL, VIA_SUB);
        cJSON_AddTrueToObject(out, "ok"); cJSON_AddStringToObject(out, "page", p); return true;
    }
    if (!strcmp(n, "draw_list")) {
        bool bad = false; char *s = kui_load_file("arts.json", 4 * 1024 * 1024, &bad); cJSON *arr = s ? cJSON_Parse(s) : NULL; free(s);
        if (bad) { cJSON_AddFalseToObject(out, "ok"); cJSON_AddStringToObject(out, "error", "data_corrupt"); return false; }
        int cnt = cJSON_GetArraySize(arr); cJSON_AddNumberToObject(out, "count", cnt);
        cJSON *rec = cJSON_AddArrayToObject(out, "recent"), *it; int k = 0;
        cJSON_ArrayForEach(it, arr) { if (k++ >= 10) break; cJSON *ts = cJSON_GetObjectItem(it, "ts"); if (cJSON_IsNumber(ts)) cJSON_AddItemToArray(rec, cJSON_CreateNumber(ts->valuedouble)); }
        cJSON_Delete(arr); cJSON_AddTrueToObject(out, "ok"); return true;
    }
    if (!strcmp(n, "vmemo_list")) {
        bool bad = false; char *s = kui_load_file("voicememo.json", 64 * 1024, &bad); cJSON *arr = s ? cJSON_Parse(s) : NULL; free(s);
        int cnt = cJSON_GetArraySize(arr), ms = 0; cJSON *it, *sm = cJSON_CreateArray(); int k = 0;
        cJSON_ArrayForEach(it, arr) { ms += (int)cJSON_GetNumberValue(cJSON_GetObjectItem(it, "ms")); const char *tx = cJSON_GetStringValue(cJSON_GetObjectItem(it, "text"));
            if (tx && *tx && k++ < 5) { char b[100]; snprintf(b, sizeof b, "%.90s", tx); cJSON_AddItemToArray(sm, cJSON_CreateString(b)); } }
        cJSON_AddNumberToObject(out, "count", cnt); cJSON_AddNumberToObject(out, "totalSec", ms / 1000); cJSON_AddItemToObject(out, "summaries", sm);
        cJSON_Delete(arr); cJSON_AddTrueToObject(out, "ok"); return true;
    }
    return false;
}

/* ---------------- 定时 ---------------- */
static lv_timer_t *s_t; static uint32_t s_sec;
static void tick(lv_timer_t *t)
{
    (void)t; s_sec++;
    kbub_tick();
    bool busy = nav_desk_active() || desk_touch_down();
    if (!busy && hal_env_poll()) kenv_sample();
    if (!busy && kenv_should_save()) kenv_save();
    if (s_sec % 60 == 5) { sched_source(); weather_source(); }
    if (s_sec % 60 == 30) thought_source();
}
void r42_host_init(void)
{
    s_boot_ms = kui_ms();
    { extern void r42_diag_init(void); r42_diag_init(); }   /* 帧率 / 渲染耗时统计 */
    kenv_host_t eh = {.read = hal_env_read, .now = now_s, .uptime = up_s, .brightness = bl, .data_dir = hal_data_dir, .alert = env_alert, .changed = env_changed};
    kenv_init(&eh);
    kb_host_t bh = {.now = now_s, .quiet = quiet, .show = bubble_ui_show, .hide = bubble_ui_hide, .event = bub_event, .rand = brand};
    kbub_init(&bh);
    ktools_exec_set_ui(ui_tool);
    extern void kapi_r42_reapply(void); kapi_r42_reapply();   /* 设置 → kbub / kenv / ktools（kbub_init 会清掉配置） */
    if (hal_env_poll()) kenv_sample();
    if (!s_t) s_t = lv_timer_create(tick, 1000, NULL);
}
