/* Kobi OS r4.3 设备端接入：息屏与夜间（kpower）、情绪（kmood）、人设与上下文组装（kpersona / kctx）、长对话自动摘要、
 * 对话记录同步的宿主回调（kapi /chats）。纯逻辑都在 kobi_core/kr43.c（主机测试 tests/test_r43.c），这里只把状态接到界面。
 * 全部在 UI 线程调用；新增静态内存 < 200 B，缓冲走 malloc（PSRAM）。 */
#include "kui.h"
#include "kapi.h"
#include "kr43.h"
#include "kbub.h"
#include "kobi_r3.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

extern kapi_ext_t g_ext;
extern bool tools_timer_running(void);
extern bool kapi_dev_ringing(void);
extern uint32_t kui_last_act(void);
extern const char *nav_top_id(void);

/* ======================= 息屏与夜间 ======================= */
static kp_state_t s_pst = KP_ACTIVE;
static int64_t s_psince;
static lv_obj_t *s_cap;          /* 暗屏 / 夜间时吞掉第一次触摸的透明层（顶层） */
static int s_bl = -1;            /* 当前设定的背光 %（-1 = 未接管） */
static kp_pose_t s_pose;
void r43_power_tick(void);
static void cap_cb(lv_event_t *e) { (void)e; kui_user_activity(); if (s_cap) lv_obj_add_flag(s_cap, LV_OBJ_FLAG_HIDDEN); r43_power_tick(); }
static void cap_show(bool on)
{
    if (!s_cap) {
        if (!on) return;
        s_cap = lv_obj_create(lv_layer_top()); lv_obj_remove_style_all(s_cap);
        lv_obj_set_size(s_cap, LV_PCT(100), LV_PCT(100)); lv_obj_add_flag(s_cap, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(s_cap, cap_cb, LV_EVENT_PRESSED, NULL);
    }
    if (on) { lv_obj_remove_flag(s_cap, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(s_cap); }
    else lv_obj_add_flag(s_cap, LV_OBJ_FLAG_HIDDEN);
}
static void bl(int v) { if (v != s_bl) { s_bl = v; hal_backlight_set(v); } }
static void kp_cfg_now(kp_cfg_t *c)
{
    kpower_cfg_defaults(c);
    c->dim_after_min = g_ext.dim_after_min; c->night_mode = g_ext.night_mode; c->night_level = g_ext.night_level; c->night_wake_s = g_ext.night_wake_s;
    c->screen_off_s = g_set.idle_off_s; c->brightness = g_set.brightness; c->night_sleep = g_ext.night_sleep;
    kapi_hhmm(g_ext.night_from, &c->night_from); kapi_hhmm(g_ext.night_to, &c->night_to);
}
static void set_state(kp_state_t st)
{
    if (st == s_pst) return;
    s_pst = st; s_psince = hal_unix_now();
    cJSON *d = cJSON_CreateObject(); cJSON_AddStringToObject(d, "state", kpower_state_id(st)); cJSON_AddNumberToObject(d, "backlight", s_bl < 0 ? g_set.brightness : s_bl);
    kapi_emit("power.state", d);
}
kp_state_t r43_power_state(void) { return s_pst; }
int r43_power_state_i(void) { return (int)s_pst; }
/* 返回 true = 已接管（调用方跳过 r4.2 的熄屏逻辑）。两项都关时完全走 r4.2 路径 */
bool r43_power_handle(void)
{
    if (!g_ext.night_mode && !g_ext.dim_after_min) {
        if (s_bl >= 0) { cap_show(false); if (!kui_screen_is_off()) hal_backlight_set(g_set.brightness); s_bl = -1; }
        set_state(kui_screen_is_off() ? KP_OFF : KP_ACTIVE);
        return false;
    }
    if (kui_screen_is_off()) { cap_show(false); s_bl = -1; set_state(KP_OFF); return true; }   /* 熄屏黑幕自己处理唤醒 */
    kp_cfg_t c; kp_cfg_now(&c);
    struct tm tm; hal_time_now(&tm);
    kp_in_t in = {lv_tick_get(), kui_last_act(), tm.tm_hour * 60 + tm.tm_min, kapi_dev_ringing(), g_set.keep_on_timer && tools_timer_running(), false};
    kp_out_t o; kp_state_t prev = s_pst == KP_OFF ? KP_ACTIVE : s_pst;
    kp_state_t st = kpower_eval(&c, &in, prev, 0, &o);
    bool desk = !strcmp(nav_top_id(), "desktop");
    switch (st) {
    case KP_OFF: cap_show(false); s_bl = -1; kui_screen_off(true); break;
    case KP_DIM: case KP_NIGHT: bl(o.backlight); cap_show(true); break;
    default: bl(o.backlight); cap_show(false); break;
    }
    if (o.pose != s_pose && KOBI && desk) {
        if (o.pose == KP_POSE_SLEEP) kobi_set_base(KOBI, "closed");
        else if (o.pose == KP_POSE_GROGGY) kobi_set_base(KOBI, "sleepy");
        else kobi_set_base(KOBI, KAPI_EXPR5[g_ext.expression]);
    }
    s_pose = o.pose;
    set_state(st);
    return true;
}
void r43_power_tick(void) { r43_power_handle(); }
static void power_get(cJSON *o)
{
    bool off = kui_screen_is_off();   /* 熄屏可能刚由 r4.2 逻辑 / BOOT 键触发，按实时状态报 */
    cJSON_AddStringToObject(o, "state", off ? "off" : kpower_state_id(s_pst));
    cJSON_AddNumberToObject(o, "backlight", off ? 0 : s_bl >= 0 ? s_bl : g_set.brightness);
    cJSON_AddBoolToObject(o, "nightWindow", kapi_night_window());
    cJSON_AddNumberToObject(o, "since", (double)s_psince);
}

/* ======================= 情绪 ======================= */
static char s_bored_bub[12];
static km_t s_km; static bool s_km_init; static const char *s_kexpr; static int64_t s_mood_ev_at; static km_state_t s_mood_ev_st = KM_N;
static void km_ctx(km_ctx_t *x)
{
    struct tm tm; hal_time_now(&tm);
    x->now = hal_unix_now(); x->idle_s = (int)((lv_tick_get() - kui_last_act()) / 1000u);
    x->night = s_pst == KP_NIGHT || s_pst == KP_NIGHT_WAKE;
    x->dnd = kapi_dnd_now(); x->paused = s_pst == KP_DIM || s_pst == KP_OFF || kui_screen_is_off();
    x->on_desktop = !strcmp(nav_top_id(), "desktop"); x->hour = tm.tm_hour; x->yday = tm.tm_yday;
}
static void km_cfg(km_cfg_t *c) { c->enabled = g_ext.mood; c->level = g_ext.mood_level; c->sleep_idle_min = g_ext.sleep_idle_min; }
static void mood_apply(const km_ctx_t *x, km_state_t prev)
{
    if (s_km.st != prev && (s_km.st != s_mood_ev_st || x->now - s_mood_ev_at >= 10)) {
        cJSON *d = cJSON_CreateObject(); cJSON_AddStringToObject(d, "state", kmood_state_id(s_km.st)); cJSON_AddStringToObject(d, "prev", kmood_state_id(prev)); cJSON_AddStringToObject(d, "cause", kmood_cause_id(s_km.cause));
        kapi_emit("mood.changed", d); s_mood_ev_at = x->now; s_mood_ev_st = s_km.st;
    }
    if (KOBI && x->on_desktop && s_pst != KP_NIGHT && s_pst != KP_NIGHT_WAKE) {
        const char *e = kmood_expr(&s_km, KAPI_EXPR5[g_ext.expression]);
        if (e != s_kexpr) { s_kexpr = e; kobi_set_base(KOBI, e); }
    } else s_kexpr = NULL;
    if (prev == KM_BORED && s_km.st != KM_BORED) {   /* 不再无聊：收起还挂着的「好无聊」气泡（开心时不该还说无聊） */
        /* 事件 how 用已有枚举 expired（协议 1.2 定的 tap|swipe|expired|api|nav，不新增值以免旧 App 解析失败）；还在排队的同样撤掉 */
        if (s_bored_bub[0]) { char id[12]; snprintf(id, sizeof id, "%s", s_bored_bub); kbub_dismiss(id, KB_EXPIRED, "expired"); }
        s_bored_bub[0] = 0;
    }
    km_bub_t b = kmood_take_bubble(&s_km);
    if (b) { char t[96]; kmood_bubble_text(b, g_ext.call_user, t, sizeof t); if (t[0]) { const kb_item_t *it = kbub_post(KB_SRC_MOOD, t, 6, false, NULL, NULL, 0); if (b == KM_BUB_BORED) snprintf(s_bored_bub, sizeof s_bored_bub, "%s", it ? it->id : ""); } }
}
/* 每秒：返回 true = 情绪接管表情（调用方跳过 r4.0 打盹逻辑） */
bool r43_mood_tick(void)
{
    if (!s_km_init) { kmood_init(&s_km, hal_unix_now()); s_km_init = true; }
    km_cfg_t c; km_cfg(&c); km_ctx_t x; km_ctx(&x);
    km_state_t prev = s_km.st;
    kmood_tick(&s_km, &c, &x);
    if (!c.enabled) { s_kexpr = NULL; return false; }
    mood_apply(&x, prev);
    return true;
}
void r43_mood_event(int ev)
{
    if (!g_ext.mood) return;
    if (!s_km_init) { kmood_init(&s_km, hal_unix_now()); s_km_init = true; }
    km_cfg_t c; km_cfg(&c); km_ctx_t x; km_ctx(&x); x.idle_s = 0;
    km_state_t prev = s_km.st;
    kmood_event(&s_km, &c, &x, (km_ev_t)ev);
    mood_apply(&x, prev);
}
static void mood_get(cJSON *o)
{
    cJSON_AddBoolToObject(o, "enabled", g_ext.mood);
    cJSON_AddStringToObject(o, "state", g_ext.mood ? kmood_state_id(s_km.st) : "calm");
    cJSON_AddStringToObject(o, "expression", g_ext.mood ? kmood_expr(&s_km, KAPI_EXPR5[g_ext.expression]) : KAPI_EXPR5[g_ext.expression]);
    cJSON_AddNumberToObject(o, "since", (double)s_km.since); cJSON_AddStringToObject(o, "cause", kmood_cause_id(s_km.cause));
}

/* ======================= 人设与上下文组装 ======================= */
int r43_persona_sys(char *out, size_t cap)
{
    kpersona_t p = {g_set.kobi_name, g_set.personality, g_ext.speech_style, g_ext.call_user, g_ext.persona, g_ext.emoji, g_set.lang};
    return kpersona_build(&p, out, cap);
}
extern cl_session_t *ai_cur_sess(void);
extern int ltm_list(const char **out, int max);
/* 组装一次请求的 messages：人设 → 记忆（r3 本地记忆 + 召回的星星）→ 会话摘要 → 最近消息（按预算） */
char *r43_build_msgs(const char *const *texts, const int *roles, int n)
{
    char *sys = malloc(4400); if (!sys) return NULL;
    r43_persona_sys(sys, 4400);
    const char *mem[40]; int nm = g_set.ltm_on ? ltm_list(mem, 20) : 0;
    cJSON *stars = NULL;
    if (g_set.ltm_on && g_ext.mem_topk > 0) {
        stars = kapi_stars_kept(); int ns = cJSON_GetArraySize(stars);
        if (ns > 0) {
            kc_star_t *st = malloc(sizeof(kc_star_t) * ns); int *idx = malloc(sizeof(int) * ns);
            if (st && idx) {
                int k = 0; cJSON *x;
                cJSON_ArrayForEach(x, stars) { const cJSON *w = cJSON_GetObjectItem(x, "what"), *im = cJSON_GetObjectItem(x, "importance"), *at = cJSON_GetObjectItem(x, "createdAt");
                    st[k].text = cJSON_IsString(w) ? w->valuestring : ""; st[k].importance = cJSON_IsNumber(im) ? im->valueint : 1; st[k].at = cJSON_IsNumber(at) ? (int64_t)at->valuedouble : 0; k++; }
                const char *q = ""; for (int i = n - 1; i >= 0; i--) if (!roles[i]) { q = texts[i]; break; }
                int got = kctx_pick_stars(st, k, q, g_ext.mem_topk, g_set.ctx_budget * 15 / 100, hal_unix_now(), idx);
                for (int i = 0; i < got && nm < 40; i++) mem[nm++] = st[idx[i]].text;
            }
            free(st); free(idx);
        }
    }
    cl_session_t *s = ai_cur_sess();
    const char *sum = s && s->sum ? s->sum : NULL;
    int covered = 0; if (sum) { covered = cl_covered(s) - (s->n - n); if (covered < 0) covered = 0; if (covered > n) covered = n; }
    kc_msg_t *m = malloc(sizeof(kc_msg_t) * (n ? n : 1));
    char *out = NULL;
    if (m) {
        for (int i = 0; i < n; i++) { m[i].text = texts[i]; m[i].ai = roles[i] != 0; }
        kc_plan_t pl; kctx_plan(m, n, covered, g_set.ctx_budget, sum ? kctx_cps(sum) : 0, &pl);
        out = kctx_build(sys, mem, nm, sum, m, n, pl.first);
        free(m);
    }
    cJSON_Delete(stars); free(sys);
    return out;
}

/* ======================= 长对话自动摘要 ======================= */
static uint32_t s_sum_sess, s_sum_upto; static char *s_sbuf; static size_t s_slen, s_scap; static bool s_sum_busy;
static void sum_cb(const char *delta, bool done, int err, void *ud)
{
    (void)ud;
    if (delta) { size_t l = strlen(delta); if (s_slen + l + 1 > s_scap) { size_t nc = (s_slen + l + 1) * 2; char *nb = realloc(s_sbuf, nc); if (!nb) return; s_sbuf = nb; s_scap = nc; } memcpy(s_sbuf + s_slen, delta, l); s_slen += l; s_sbuf[s_slen] = 0; }
    if (!done) return;
    s_sum_busy = false;
    kui_chats_load();
    cl_session_t *s = cl_find(&g_chats, s_sum_sess);
    if (s && kui_chat_sess_load(s)) {
        const char *t = s_sbuf ? s_sbuf : ""; while (*t == ' ' || *t == '\n') t++;
        if (!err && !kctx_sum_check(t)) { cl_set_summary(s, t, s_sum_upto, hal_unix_now()); kui_chat_sess_save(s); kapi_chats_changed(s->id, "summary"); }
        else if (!err) { if (s->sum_fail < 255) s->sum_fail++; kui_chat_sess_save(s); }   /* 不合格：丢弃，保留旧摘要；联网失败不计数，下轮再试 */
    }
    free(s_sbuf); s_sbuf = NULL; s_slen = s_scap = 0;
}
/* 回复完成后调用：需要时在后台压缩最旧的一段（不阻塞用户；未配置 AI / 关闭 / 离线不生成） */
void r43_after_reply(void)
{
    if (!g_ext.auto_sum || s_sum_busy || !g_ext.save_chats) return;
    cl_session_t *s = ai_cur_sess(); if (!s || !s->loaded || s->sum_fail >= 3 || s->n < 6) return;
    hal_ai_cfg_t c; if (!kui_ai_cfg(&c)) return;
    kc_msg_t *m = malloc(sizeof(kc_msg_t) * s->n); if (!m) { memset(&c, 0, sizeof c); return; }
    for (int i = 0; i < s->n; i++) { m[i].text = s->m[i].text; m[i].ai = s->m[i].ai; }
    kc_plan_t pl; kctx_plan(m, s->n, cl_covered(s), g_set.ctx_budget, s->sum ? kctx_cps(s->sum) : 0, &pl);
    if (pl.need_sum) {
        char *js = kctx_sum_messages(s->sum, m, pl.sum_from, pl.sum_to);
        if (js) {
            s_sum_sess = s->id; s_sum_upto = s->m[pl.sum_to - 1].q; s_sum_busy = true;
            free(s_sbuf); s_sbuf = NULL; s_slen = s_scap = 0;
            hal_ai_chat_async(&c, js, 700, sum_cb, NULL); free(js);
        }
    }
    free(m); memset(&c, 0, sizeof c);
}

/* ======================= kapi 宿主回调 ======================= */
static chatlog_t *chatlog(void) { kui_chats_load(); return &g_chats; }
static uint32_t chat_open(void) { cl_session_t *s = ai_cur_sess(); return s ? s->id : 0; }
static void app_connected(void) { r43_mood_event(KM_EV_APP); }   /* App 刚连上 → 好奇（DESIGN §5.1） */
#ifdef KOBI_SIM
void r43_debug_app_connected(void) { app_connected(); }
#endif
void r43_host_fill(kapi_host_t *h)
{
    h->power_get = power_get; h->mood_get = mood_get; h->chatlog = chatlog; h->chat_open_id = chat_open;
    h->app_connected = app_connected;
}
