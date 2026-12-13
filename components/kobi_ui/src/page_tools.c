/* 计时器 / 时长设置 / 番茄钟 / 专注设置（原型 pages-apps.js）
 * 计时按绝对结束时刻计算；结束时发通知横幅并响一次提示音。 */
#include "kui.h"
#include "cJSON.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include <time.h>

extern void nav_back_cb(lv_event_t *e);

/* ================= M3E 波浪进度环（活动段为波浪线，剩余轨道细直线，两段之间留缝） ================= */
typedef struct {
    lv_obj_t *img; lv_image_dsc_t dsc; uint32_t *buf; rz_t rz; int size;
    float frac, amp, amp_t, ph; lv_color_t color; float stroke, max_amp; int waves; lv_timer_t *t;
} ring_t;
static void ring_render(ring_t *r)
{
    int S = r->size;
    memset(r->buf, 0, (size_t)S * S * 4);
    float c = S / 2.f, R = c - r->stroke / 2 - r->max_amp - 1, TT = 6.2831853f, gap = 7 / R;
    float f = r->frac < 0 ? 0 : r->frac > 1 ? 1 : r->frac, e = TT * f;
    static float *pts;   /* 6.4 KB 多边形暂存：首次用时从堆（PSRAM）取，不占内部 SRAM 静态区（r4.2 B） */
    if (!pts && !(pts = (float *)malloc(sizeof(float) * 2 * 2 * 400))) return;
    /* 带状多边形：沿中心线两侧各偏移 stroke/2；端点用小半圆近似（多取点） */
    #define BAND(t0, t1, amp, col, opa) do { \
        int n = (int)((t1 - t0) / TT * 180) + 2; if (n > 380) n = 380; int m = 0; \
        for (int i = 0; i <= n; i++) { float t = t0 + (t1 - t0) * i / n; float rr = R + amp * sinf(r->waves * t + r->ph) + r->stroke / 2; \
            pts[2 * m] = c + rr * cosf(t - TT / 4); pts[2 * m + 1] = c + rr * sinf(t - TT / 4); m++; } \
        for (int i = 0; i <= 8; i++) { float a = (float)i / 8 * 3.14159f; float t = t1; float rr = R + amp * sinf(r->waves * t + r->ph); \
            float nx = cosf(t - TT / 4), ny = sinf(t - TT / 4), tx = -ny, ty = nx; \
            pts[2 * m] = c + rr * nx + (nx * cosf(a) + tx * sinf(a)) * r->stroke / 2; pts[2 * m + 1] = c + rr * ny + (ny * cosf(a) + ty * sinf(a)) * r->stroke / 2; m++; } \
        for (int i = n; i >= 0; i--) { float t = t0 + (t1 - t0) * i / n; float rr = R + amp * sinf(r->waves * t + r->ph) - r->stroke / 2; \
            pts[2 * m] = c + rr * cosf(t - TT / 4); pts[2 * m + 1] = c + rr * sinf(t - TT / 4); m++; } \
        for (int i = 0; i <= 8; i++) { float a = (float)i / 8 * 3.14159f; float t = t0; float rr = R + amp * sinf(r->waves * t + r->ph); \
            float nx = cosf(t - TT / 4), ny = sinf(t - TT / 4), tx = -ny, ty = nx; \
            pts[2 * m] = c + rr * nx - (nx * cosf(a) + tx * sinf(a)) * r->stroke / 2; pts[2 * m + 1] = c + rr * ny - (ny * cosf(a) + ty * sinf(a)) * r->stroke / 2; m++; } \
        rz_poly(&r->rz, pts, m); rz_fill_argb(&r->rz, r->buf, col, opa, NULL); } while (0)
    if (f >= .9995f) BAND(0, TT, r->amp, r->color, 1.f);
    else {
        if (f > .0005f) BAND(0, e, r->amp, r->color, 1.f);
        float a0 = f <= .0005f ? 0 : e + gap, a1 = f <= .0005f ? TT : TT - gap;
        if (a1 > a0) { float sw = r->stroke; r->stroke = sw; BAND(a0, a1, 0, T.sc_highest, 1.f); }
    }
    #undef BAND
    lv_image_cache_drop(&r->dsc);
    lv_obj_invalidate(r->img);
}
static void ring_tick(lv_timer_t *t)
{
    ring_t *r = (ring_t *)lv_timer_get_user_data(t);
    float d = r->amp_t - r->amp;
    if (fabsf(d) > .01f) r->amp += d * .15f; else r->amp = r->amp_t;
    if (r->amp_t > 0 || r->amp > .01f) { r->ph -= .033f * 1.6f; ring_render(r); }
}
static ring_t *ring_create(lv_obj_t *parent, int size, float stroke, lv_color_t color, float amp, int waves)
{
    ring_t *r = (ring_t *)calloc(1, sizeof(ring_t));
    r->size = size; r->stroke = stroke; r->color = color; r->max_amp = amp; r->waves = waves; r->frac = 1;
    r->buf = (uint32_t *)lv_malloc((size_t)size * size * 4);
    rz_init(&r->rz, size, size);
    r->dsc.header.magic = LV_IMAGE_HEADER_MAGIC; r->dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
    r->dsc.header.w = size; r->dsc.header.h = size; r->dsc.header.stride = size * 4;
    r->dsc.data = (const uint8_t *)r->buf; r->dsc.data_size = size * size * 4;
    r->img = lv_image_create(parent);
    lv_image_set_src(r->img, &r->dsc);
    r->t = lv_timer_create(ring_tick, 33, r);
    ring_render(r);
    return r;
}
static void ring_set(ring_t *r, float frac, bool wavy) { r->frac = frac; r->amp_t = wavy ? r->max_amp : 0; ring_render(r); }
static void ring_free(ring_t *r) { if (!r) return; lv_timer_delete(r->t); lv_image_cache_drop(&r->dsc); rz_free(&r->rz); lv_free(r->buf); free(r); }

static void fmt_dur(char *o, size_t cap, int sec)
{
    if (sec < 0) sec = 0;
    int h = sec / 3600, m = sec % 3600 / 60, s = sec % 60;
    if (h) snprintf(o, cap, "%d:%02d:%02d", h, m, s); else snprintf(o, cap, "%02d:%02d", m, s);
}
static uint32_t now_ms(void) { return lv_tick_get(); }

/* ================= 计时器服务 ================= */
typedef enum { T_IDLE, T_RUN, T_PAUSE } tstate_t;
static struct { tstate_t st; int dur; uint32_t end_at; int remain_ms; } TS = {T_IDLE, 300, 0, 300000};
static int timer_left_ms(void) { return TS.st == T_RUN ? (int)(TS.end_at - now_ms()) : TS.remain_ms; }

/* 番茄钟服务 */
typedef enum { PH_FOCUS, PH_SHORT, PH_LONG } phase_t;
typedef struct { int focus, shortb, longb; phase_t ph; tstate_t st; int done; uint32_t end_at; int remain_ms, active_s; } pomo_state_t;
static pomo_state_t PS = {25, 5, 15, PH_FOCUS, T_IDLE, 0, 0, 25 * 60000, 0};
static int pomo_len_ms(void) { return (PS.ph == PH_FOCUS ? PS.focus : PS.ph == PH_SHORT ? PS.shortb : PS.longb) * 60000; }
static int pomo_duration(void) { return PS.st == T_IDLE ? pomo_len_ms() / 1000 : PS.active_s; }
static int pomo_left_ms(void) { return PS.st == T_RUN ? (int)(PS.end_at - now_ms()) : PS.remain_ms; }
static void (*s_pomo_phase_end)(void);
static void pomo_next(bool count)
{
    if (PS.ph == PH_FOCUS) { if (count) PS.done++; PS.ph = (PS.done % 4 == 0 && PS.done > 0 && count) ? PH_LONG : PH_SHORT; }
    else PS.ph = PH_FOCUS;
    PS.st = T_IDLE; PS.remain_ms = pomo_len_ms();
}

/* Only wall-clock deadlines from a calibrated clock may survive a power cycle.
   While powered, LVGL monotonic ticks remain authoritative even after sync. */
static int64_t trusted_now(void)
{
    int64_t now = hal_time_source() ? hal_unix_now() : 0;
    return now >= KOBI_TRUST_EPOCH ? now : 0;
}
static int64_t s_anchor;
static uint32_t s_anchor_tick;
static int secs_left(int left_ms) { return left_ms > 0 ? (left_ms + 999) / 1000 : 0; }
static bool persist_timer(int64_t now)
{
    char b[96]; int left = secs_left(timer_left_ms());
    tp_state_t t = {TS.st, TS.dur, TS.st == T_RUN && now ? now + left : 0, left, 0, 0};
    tp_to_str(&t, b, sizeof b); return hal_kv_set_str_checked("tmr_st", b);
}
static bool persist_pomo(int64_t now)
{
    char b[96]; int left = secs_left(pomo_left_ms());
    tp_state_t t = {PS.st, pomo_duration(), PS.st == T_RUN && now ? now + left : 0, left, PS.ph, PS.done};
    tp_to_str(&t, b, sizeof b); return hal_kv_set_str_checked("pomo_st", b);
}
static void persist(void)
{
    int64_t now = trusted_now();
    bool timer = persist_timer(now), pomo = persist_pomo(now);
    if (timer && pomo) { s_anchor = now; s_anchor_tick = now_ms(); }
}
bool tools_timer_running(void) { return TS.st == T_RUN || PS.st == T_RUN; }
static lv_timer_t *s_svc;
static void svc_init(void);
void tools_service_start(void) { svc_init(); }
static void finish_timer(bool restored)
{
    int old_remain = TS.remain_ms;
    TS.st = T_IDLE; TS.remain_ms = TS.dur * 1000;
    /* Commit the consumed occurrence before any visible/audible effects. */
    if (!persist_timer(0)) { TS.st = T_RUN; TS.remain_ms = old_remain; return; }
    kui_notify(NK_TIMER, "timer", "计时结束", restored ? "计时在关机期间到点" : "设定的时间到了", "timer", 0);
}
static void finish_pomo(bool restored)
{
    pomo_state_t old = PS;
    bool focus = PS.ph == PH_FOCUS;
    pomo_next(true);   /* 下一阶段需要手动开始 */
    if (!persist_pomo(0)) { PS = old; return; }
    kui_notify(NK_POMO, "tomato", focus ? "专注完成" : "休息结束",
               restored ? "在关机期间到点" : focus ? "休息一下吧" : "准备开始下一轮专注", "pomo", 0);
    if (s_pomo_phase_end) s_pomo_phase_end();
}
static void svc_tick(lv_timer_t *t)
{
    (void)t;
    if (TS.st == T_RUN && timer_left_ms() <= 0) finish_timer(false);
    if (PS.st == T_RUN && pomo_left_ms() <= 0) finish_pomo(false);
    if (tools_timer_running()) {
        int64_t now = trusted_now();
        int64_t jump = now - s_anchor - (now_ms() - s_anchor_tick) / 1000;
        if ((now != 0) != (s_anchor != 0) || (now && (jump > 2 || jump < -2))) {
            /* Refresh the persisted deadline without altering the running timer. */
            bool timer = TS.st != T_RUN || persist_timer(now);
            bool pomo = PS.st != T_RUN || persist_pomo(now);
            if (timer && pomo) { s_anchor = now; s_anchor_tick = now_ms(); }
        }
    }
}
static void svc_init(void)
{
    if (s_svc) return;
    TS.dur = LV_CLAMP(1, hal_kv_get_i32("timer_dur", 300), TP_MAX_SEC); TS.remain_ms = TS.dur * 1000;
    PS.focus = LV_CLAMP(5, hal_kv_get_i32("pomo_f", 25), 60);
    PS.shortb = LV_CLAMP(1, hal_kv_get_i32("pomo_s", 5), 30);
    PS.longb = LV_CLAMP(5, hal_kv_get_i32("pomo_l", 15), 45);
    PS.remain_ms = pomo_len_ms();
    char b[96]; tp_state_t t; bool due; int64_t now = trusted_now();
    s_anchor = now; s_anchor_tick = now_ms();
    if (hal_kv_get_str("tmr_st", b, sizeof b) && tp_from_str(&t, b)) {
        bool was_running = t.st == T_RUN;
        TS.dur = t.dur_s; TS.remain_ms = TS.dur * 1000;
        int left = tp_restore(&t, now, &due);
        if (due || t.st == T_RUN) { TS.st = T_RUN; TS.end_at = now_ms() + left * 1000; }
        if (due) finish_timer(true);
        else if (t.st == T_PAUSE) { TS.st = T_PAUSE; TS.remain_ms = left * 1000; if (was_running) persist_timer(0); }
    }
    if (hal_kv_get_str("pomo_st", b, sizeof b) && tp_from_str(&t, b)) {
        PS.ph = (phase_t)LV_CLAMP(0, t.phase, 2); PS.done = t.done; PS.remain_ms = pomo_len_ms(); PS.active_s = t.dur_s;
        if (t.st != T_IDLE) {
            bool was_running = t.st == T_RUN;
            int left = tp_restore(&t, now, &due);
            if (due || t.st == T_RUN) { PS.st = T_RUN; PS.end_at = now_ms() + left * 1000; }
            if (due) finish_pomo(true);
            else if (t.st == T_PAUSE) { PS.st = T_PAUSE; PS.remain_ms = left * 1000; if (was_running) persist_pomo(0); }
        }
    }
    s_svc = lv_timer_create(svc_tick, 250, NULL);
}

/* ================= 计时器页 ================= */
static ring_t *s_ring;
static lv_obj_t *s_ts_ic;
static lv_obj_t *s_tt, *s_ts, *s_main, *s_main_ic, *s_main_l, *s_reset, *s_left;
static lv_timer_t *s_draw;
static int s_last_state = -1;
static void timer_draw(lv_timer_t *t)
{
    (void)t;
    char b[32];
    int L = timer_left_ms();
    fmt_dur(b, sizeof b, (L + 999) / 1000);
    lv_label_set_text(s_tt, b);
    lv_obj_set_style_text_font(s_tt, strlen(b) > 5 ? &kobi_font_d26 : &kobi_font_d38, 0);
    /* r3.2：原型 .tt 38px、字距 −1.2，圆环中心 x=92、基线 128（相对 s_left 原点 14,46） */
    lv_obj_update_layout(s_tt);
    kui_place_baseline(s_tt, 78 - lv_obj_get_width(s_tt) / 2, strlen(b) > 5 ? 124 - 46 : 128 - 46);
    ring_set(s_ring, TS.st == T_IDLE ? 1 : (float)L / (TS.dur * 1000), TS.st == T_RUN);
    if (TS.st == T_RUN) {
        struct tm tm; hal_time_now(&tm);
        int add = L / 1000; int mm = tm.tm_hour * 60 + tm.tm_min + (tm.tm_sec + add) / 60;
        snprintf(b, sizeof b, "%02d:%02d", mm / 60 % 24, mm % 60);
    }
    lv_label_set_text(s_ts, TS.st == T_RUN ? b : TS.st == T_PAUSE ? "已暂停" : "设置");
    if (s_ts_ic) {
        kui_icon_set(s_ts_ic, TS.st == T_RUN ? "bell" : "edit", 11);
        bool ic = TS.st != T_PAUSE;
        if (!ic) lv_obj_add_flag(s_ts_ic, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(s_ts_ic, LV_OBJ_FLAG_HIDDEN);
        /* 原型 .ts：图标 11px + 3px + 文字，整体以圆环中心居中，文字基线 148.5 */
        lv_obj_update_layout(s_ts);
        int w = lv_obj_get_width(s_ts) + (ic ? 14 : 0), x0 = 78 - w / 2;
        lv_obj_set_pos(s_ts_ic, x0, 139 - 46);
        kui_place_baseline(s_ts, x0 + (ic ? 14 : 0), 148 - 46);
    }
    if ((int)TS.st != s_last_state) {
        s_last_state = TS.st;
        bool run = TS.st == T_RUN;
        kui_icon_set(s_main_ic, run ? "pause" : "play", 24);
        lv_label_set_text(s_main_l, run ? "暂停" : TS.st == T_PAUSE ? "继续" : "开始");
        lv_obj_set_style_radius(s_main, run ? 22 : 36, 0);
        lv_obj_set_style_bg_color(s_main, run ? T.secondary_c : T.primary, 0);
        lv_obj_set_style_image_recolor(s_main_ic, run ? T.on_secondary_c : T.on_primary, 0);
        lv_obj_set_style_text_color(s_main_l, run ? T.on_secondary_c : T.on_primary, 0);
        if (TS.st == T_IDLE) lv_obj_add_state(s_reset, LV_STATE_DISABLED); else lv_obj_remove_state(s_reset, LV_STATE_DISABLED);
        lv_obj_set_style_opa(s_left, TS.st == T_PAUSE ? 140 : 255, 0);
    }
}
static void timer_main(lv_event_t *e)
{
    (void)e;
    if (TS.st == T_RUN) { TS.remain_ms = LV_MAX(0, timer_left_ms()); TS.st = T_PAUSE; }
    else { TS.end_at = now_ms() + TS.remain_ms; TS.st = T_RUN; }
    persist();
    timer_draw(NULL);
}
static void reset_yes(bool yes, void *ud) { (void)ud; if (yes) { TS.st = T_IDLE; TS.remain_ms = TS.dur * 1000; persist(); } }
static void timer_reset(lv_event_t *e)
{
    (void)e;
    if (TS.st == T_RUN) { kui_confirm("重置计时？", "正在进行的计时将被清除。", "重置", true, reset_yes, NULL); return; }
    reset_yes(true, NULL);
}
static void timer_set_cb(lv_event_t *e) { (void)e; if (TS.st == T_IDLE) nav_go(&PAGE_TIMERSET, NULL, VIA_SUB); }
static lv_obj_t *xbtn(lv_obj_t *p, const char *icon, const char *txt, int w, int h, bool pri, lv_event_cb_t cb, lv_obj_t **ic, lv_obj_t **lb)
{
    lv_obj_t *b = kui_obj(p);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, h / 2, 0);
    lv_obj_set_style_radius(b, h / 4, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(b, pri ? T.primary : T.sc_high, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_opa(b, 97, LV_STATE_DISABLED);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, 6, 0);
    lv_color_t fg = pri ? T.on_primary : T.on_surface;
    lv_obj_t *i = kui_icon(b, icon, pri && h > 50 ? 24 : 18, fg);
    lv_obj_t *l = txt ? kui_label(b, txt, pri && h > 50 ? F_TITLE_M : &kobi_font_b12, fg) : NULL;
    if (ic) *ic = i;
    if (lb) *lb = l;
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}
static void tmr_create(lv_obj_t *root, void *p)
{
    (void)p;
    svc_init();
    kui_bar(root, "计时器", NULL);
    s_left = kui_obj(root);
    lv_obj_set_pos(s_left, 14, 46); lv_obj_set_size(s_left, 156, 156);
    s_ring = ring_create(s_left, 156, 6, T.primary, 1.6f, 16);
    lv_obj_t *tb = kui_obj(s_left);
    lv_obj_add_flag(tb, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(tb, 120, 80); lv_obj_center(tb);
    lv_obj_add_event_cb(tb, timer_set_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_size(tb, 156, 156); lv_obj_set_pos(tb, 0, 0);
    s_tt = kui_label(tb, "", &kobi_font_d38, T.on_surface);
    lv_obj_set_style_text_letter_space(s_tt, -1, 0);
    s_ts = kui_label(tb, "", &kobi_font_b11, T.on_surface_var);
    s_ts_ic = kui_icon(tb, "edit", 11, T.on_surface_var);
    /* 原型量尺：主按钮 (187,77) 118×72，图标 26px 中心 (246,104)，「开始」12px 基线 131；副按钮 (187,159) 118×40，图标 18 在 (221.5,172)，文字基线 185 */
    s_main = xbtn(root, "play", "开始", 118, 72, true, timer_main, &s_main_ic, &s_main_l);
    lv_obj_set_pos(s_main, 187, 77); lv_obj_set_layout(s_main, LV_LAYOUT_NONE);
    lv_obj_set_style_text_font(s_main_l, &kobi_font_b12, 0);
    lv_obj_set_pos(s_main_ic, 234 - 187, 92 - 77);
    lv_obj_update_layout(s_main_l);
    kui_place_baseline(s_main_l, 59 - lv_obj_get_width(s_main_l) / 2, 131 - 77);
    lv_obj_t *rsl;
    s_reset = xbtn(root, "restart", "重置", 118, 40, false, timer_reset, NULL, &rsl);
    lv_obj_set_pos(s_reset, 187, 159); lv_obj_set_layout(s_reset, LV_LAYOUT_NONE);
    lv_obj_set_pos(lv_obj_get_child(s_reset, 0), 221 - 187, 172 - 159);
    kui_place_baseline(rsl, 245 - 187, 185 - 159);
    s_last_state = -1;
    timer_draw(NULL);
    s_draw = lv_timer_create(timer_draw, 200, NULL);
}
static void timer_destroy(void) { lv_timer_delete(s_draw); ring_free(s_ring); s_ring = NULL; s_ts_ic = NULL; }
const kui_page_def_t PAGE_TIMER = {"timer", tmr_create, timer_destroy, false};

/* ================= 时长设置：三个滚轮共用一条横贯的选中带 ================= */
static lv_obj_t *s_ok;
/* r3.2：原型 mkWheel 复刻（替代 lv_roller）：行高 34、选中行居中于 73；离中心 d 行的数字缩到 1−0.1·min(d,2)（用 22/20/18px 三档字号代替缩放，
 * 不生成离屏图层）、不透明度 1−0.32·min(d,2.4)；选中行 600 字重、on-primary-container 色；上下 28% 渐隐（原型 mask） */
typedef struct { lv_obj_t *box; lv_obj_t *it[60]; int n, sel; float off; int base_y; float base_off; } wheel_t;
static wheel_t s_wh[3];
static void wheel_draw(wheel_t *w)
{
    const int H = 180, IH = 34, C = 73;
    for (int i = 0; i < w->n; i++) {
        lv_obj_t *l = w->it[i];
        float y = C + i * IH - w->off;
        if (y < -IH || y > H) { lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN); continue; }
        lv_obj_remove_flag(l, LV_OBJ_FLAG_HIDDEN);
        float dist = fabsf(y - C) / IH; bool sel = dist < .5f;
        float sc = 1 - (dist < 2 ? dist : 2) * .1f;
        const lv_font_t *f = sel ? &kobi_font_w22b : sc > .95f ? &kobi_font_d22 : sc > .85f ? &kobi_font_d20 : &kobi_font_d18;
        lv_obj_set_style_text_font(l, f, 0);
        lv_obj_set_style_text_color(l, sel ? T.on_primary_c : T.on_surface_var, 0);
        float op = 1 - (dist < 2.4f ? dist : 2.4f) * .32f;
        float cy = y + IH / 2.f, m = cy < H * .28f ? cy / (H * .28f) : cy > H * .72f ? (H - cy) / (H * .28f) : 1;   /* 原型 .wc 渐隐 */
        if (m < 0) m = 0;
        lv_obj_set_style_text_opa(l, (lv_opa_t)(255 * op * m), 0);
        lv_obj_update_layout(l);
        /* 基线：未缩放时 y+24.6，按行中心缩放 */
        int bl = (int)lroundf(cy + (22.6f - 17) * sc);   /* 量尺校正：比按字体度量估算高 2px */
        kui_place_baseline(l, 34 - lv_obj_get_width(l) / 2, bl);
    }
}
static void wheel_ev(lv_event_t *e)
{
    wheel_t *w = (wheel_t *)lv_event_get_user_data(e);
    lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) { w->base_y = p.y; w->base_off = w->off; }
    else if (c == LV_EVENT_PRESSING) {
        float o = w->base_off - (p.y - w->base_y);
        if (o < -34) o = -34; if (o > w->n * 34) o = w->n * 34;
        w->off = o; wheel_draw(w);
    } else if (c == LV_EVENT_RELEASED) {
        int i;
        if (LV_ABS(p.y - w->base_y) < 6) { lv_area_t a; lv_obj_get_coords(w->box, &a); i = w->sel + (int)lroundf((p.y - a.y1 - 73 - 17) / 34.f); }
        else i = (int)lroundf(w->off / 34);
        if (i < 0) i = 0; if (i >= w->n) i = w->n - 1;
        w->sel = i; w->off = i * 34.f; wheel_draw(w);
        lv_obj_send_event(w->box, LV_EVENT_VALUE_CHANGED, NULL);
    }
}
static void wheel_make(wheel_t *w, lv_obj_t *p, int x, int y, int n, int sel)
{
    w->box = kui_obj(p); lv_obj_set_pos(w->box, x, y); lv_obj_set_size(w->box, 80, 180);
    lv_obj_add_flag(w->box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(w->box, LV_OBJ_FLAG_GESTURE_BUBBLE);
    w->n = n; w->sel = sel; w->off = sel * 34.f;
    for (int i = 0; i < n; i++) { char b[4]; snprintf(b, sizeof b, "%02d", i); w->it[i] = kui_label(w->box, b, &kobi_font_d22, T.on_surface_var); }
    lv_obj_add_event_cb(w->box, wheel_ev, LV_EVENT_PRESSED, w);
    lv_obj_add_event_cb(w->box, wheel_ev, LV_EVENT_PRESSING, w);
    lv_obj_add_event_cb(w->box, wheel_ev, LV_EVENT_RELEASED, w);
    wheel_draw(w);
}
static char OPT24[24 * 3 + 1], OPT60[60 * 3 + 1];
static void build_opts(void)
{
    if (OPT24[0]) return;
    char *p = OPT24; for (int i = 0; i < 24; i++) p += sprintf(p, i ? "\n%02d" : "%02d", i);
    p = OPT60; for (int i = 0; i < 60; i++) p += sprintf(p, i ? "\n%02d" : "%02d", i);
}
static void tset_chk(lv_event_t *e)
{
    (void)e;
    int tot = s_wh[0].sel * 3600 + s_wh[1].sel * 60 + s_wh[2].sel;
    if (tot) lv_obj_remove_state(s_ok, LV_STATE_DISABLED); else lv_obj_add_state(s_ok, LV_STATE_DISABLED);
}
static void tset_ok(lv_event_t *e)
{
    (void)e;
    int tot = s_wh[0].sel * 3600 + s_wh[1].sel * 60 + s_wh[2].sel;
    if (tot > 0 && TS.st == T_IDLE) { TS.dur = tot; TS.remain_ms = tot * 1000; hal_kv_set_i32("timer_dur", tot); persist_timer(0); }
    nav_back();
}
static lv_obj_t *roller(lv_obj_t *p, const char *opts, int sel)
{
    lv_obj_t *r = lv_roller_create(p);
    lv_roller_set_options(r, opts, LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(r, 5);
    lv_roller_set_selected(r, sel, LV_ANIM_OFF);
    lv_obj_set_width(r, 74);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(r, 0, 0);
    lv_obj_set_style_text_font(r, &kobi_font_d22, 0);
    lv_obj_set_style_text_color(r, T.on_surface_var, 0);
    lv_obj_set_style_text_opa(r, 110, 0);
    lv_obj_set_style_text_line_space(r, 12, 0);
    lv_obj_set_style_text_align(r, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_SELECTED);
    lv_obj_set_style_text_color(r, T.on_primary_c, LV_PART_SELECTED);
    lv_obj_set_style_text_opa(r, 255, LV_PART_SELECTED);
    lv_obj_set_style_text_font(r, &kobi_font_d26, LV_PART_SELECTED);
    lv_obj_add_event_cb(r, tset_chk, LV_EVENT_VALUE_CHANGED, NULL);
    return r;
}
static void tset_create(lv_obj_t *root, void *p)
{
    (void)p;
    build_opts();
    lv_obj_t *right;
    kui_bar(root, "设置时长", &right);
    s_ok = kui_ibtn(right, "check", 20, IB_FILLED, tset_ok, NULL);
    lv_obj_set_style_opa(s_ok, 97, LV_STATE_DISABLED);
    /* 原型 .tset：左右 24、顶 44、高 180；选中带 (24,117) 272×34 圆角 17；三列各宽 80、间距 16；单位 10.5px/600、透明 .7，右缘距列右 14；冒号 20px/600、透明 .45 */
    lv_obj_t *band = kui_obj(root);
    lv_obj_set_size(band, 272, 34); lv_obj_set_pos(band, 24, 117);
    lv_obj_set_style_radius(band, 17, 0); lv_obj_set_style_bg_color(band, T.primary_c, 0); lv_obj_set_style_bg_opa(band, LV_OPA_COVER, 0);
    int d = TS.dur;
    wheel_make(&s_wh[0], root, 24, 44, 24, d / 3600); wheel_make(&s_wh[1], root, 120, 44, 60, d % 3600 / 60); wheel_make(&s_wh[2], root, 216, 44, 60, d % 60);
    for (int i = 0; i < 3; i++) lv_obj_add_event_cb(s_wh[i].box, tset_chk, LV_EVENT_VALUE_CHANGED, NULL);
    const char *u[] = {"时", "分", "秒"};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *l = kui_label(root, u[i], &kobi_font_b11, T.on_primary_c); lv_obj_set_style_text_opa(l, 178, 0);
        lv_obj_update_layout(l);
        kui_place_baseline(l, 24 + i * 96 + 66 - lv_obj_get_width(l), 137);
    }
    for (int i = 0; i < 2; i++) {
        lv_obj_t *l = kui_label(root, ":", &kobi_font_b20d, T.on_primary_c); lv_obj_set_style_text_opa(l, 115, 0);
        lv_obj_update_layout(l);
        kui_place_baseline(l, (i ? 208 : 112) - lv_obj_get_width(l) / 2, 139);
    }
    tset_chk(NULL);
}
const kui_page_def_t PAGE_TIMERSET = {"timerSet", tset_create, NULL, false};

/* ================= 番茄钟 ================= */
static ring_t *s_pring;
static kobi_t *s_pk;
static lv_obj_t *s_ph, *s_rd, *s_tm, *s_pmain, *s_pmain_ic, *s_pmain_l;
static lv_timer_t *s_pdraw;
static int s_pkey = -1; static float s_pt;
static void pomo_phase_end(void) { if (s_pk) kobi_emote(s_pk, "happy", 1600); s_pkey = -1; }
static void pomo_draw(lv_timer_t *t)
{
    (void)t;
    char b[16];
    int L = pomo_left_ms();
    fmt_dur(b, sizeof b, (L + 999) / 1000);
    lv_label_set_text(s_tm, b);
    bool foc = PS.ph == PH_FOCUS;
    ring_set(s_pring, (float)L / (pomo_duration() * 1000), PS.st == T_RUN);
    int key = PS.ph * 100 + PS.st * 10 + PS.done;
    if (key != s_pkey) {
        s_pkey = key;
        lv_label_set_text(s_ph, foc ? "专注" : PS.ph == PH_SHORT ? "短休息" : "长休息");
        lv_obj_set_style_bg_color(s_ph, foc ? T.tertiary_c : T.secondary_c, 0);
        lv_obj_set_style_text_color(s_ph, foc ? T.on_tertiary_c : T.on_secondary_c, 0);
        s_pring->color = foc ? T.tertiary : T.secondary;
        lv_obj_clean(s_rd);
        int n = PS.done % 4; bool full = PS.ph == PH_LONG && n == 0 && PS.done > 0;
        for (int i = 0; i < 4; i++) {
            bool done = full || i < n, cur = !full && i == n && foc;
            lv_obj_t *d = kui_obj(s_rd);
            lv_obj_set_size(d, cur ? 14 : 6, 6); lv_obj_set_style_radius(d, 3, 0);
            /* 原型 .rd i.c：tertiary 45% 混 outline-var；.d：tertiary */
            lv_color_t ac = foc ? T.tertiary : T.secondary;
            lv_obj_set_style_bg_color(d, done ? ac : cur ? lv_color_mix(ac, T.outline_var, 115) : T.outline_var, 0);
            lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        }
        bool run = PS.st == T_RUN;
        kui_icon_set(s_pmain_ic, run ? "pause" : "play", 20);
        lv_label_set_text(s_pmain_l, run ? "暂停" : PS.st == T_PAUSE ? "继续" : "开始");
        lv_obj_set_style_radius(s_pmain, run ? 16 : 24, 0);
        if (s_pk) {
            if (run && foc) kobi_set_base(s_pk, "listen");
            else kobi_set_base(s_pk, "calm");
            *kobi_phys(s_pk).breath_rate = run ? (foc ? .75f : .6f) : 1;
        }
    }
    /* 专注中缓慢观察；休息中放松，偶尔困倦眯眼 */
    s_pt -= .2f;
    if (s_pt < 0 && s_pk) {
        s_pt = kui_rnd(6, 14);
        if (PS.st == T_RUN && !foc && kui_rnd(0, 1) < .35f) kobi_expr(s_pk, "sleepy", 2200);
        else kobi_look(s_pk, kui_rnd(-.6f, .6f), kui_rnd(-.3f, .3f), (int)kui_rnd(800, 1600), .6f);
    }
}
static void pomo_start(void)
{
    if (PS.st == T_IDLE) { PS.active_s = pomo_len_ms() / 1000; PS.remain_ms = PS.active_s * 1000; }
    PS.end_at = now_ms() + PS.remain_ms;
    PS.st = T_RUN;
}
static void pomo_main(lv_event_t *e)
{
    (void)e;
    if (PS.st == T_RUN) { PS.remain_ms = LV_MAX(0, pomo_left_ms()); PS.st = T_PAUSE; }
    else pomo_start();
    persist();
    s_pkey = -1; pomo_draw(NULL);
}
static void pomo_reset_yes(bool y, void *u) { (void)u; if (y) { PS.st = T_IDLE; PS.remain_ms = pomo_len_ms(); s_pkey = -1; persist(); } }
static void pomo_reset(lv_event_t *e) { (void)e; if (PS.st == T_RUN) kui_confirm("重置当前阶段？", "本轮不计入完成次数。", "重置", true, pomo_reset_yes, NULL); else pomo_reset_yes(true, NULL); }
static lv_obj_t *s_menu;
static void menu_close(void) { if (s_menu) { lv_obj_delete(s_menu); s_menu = NULL; } }
static void menu_pick(lv_event_t *e)
{
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    menu_close();
    if (k == 0) { pomo_next(false); s_pkey = -1; persist(); }      /* 跳过：不计数 */
    else if (k == 1) nav_go(&PAGE_POMOSET, NULL, VIA_SUB);
}
static void scrim_cb(lv_event_t *e) { (void)e; menu_close(); }
static void pomo_more(lv_event_t *e)
{
    (void)e;
    s_menu = kui_obj(nav_overlay());
    lv_obj_set_size(s_menu, 320, 240); lv_obj_add_flag(s_menu, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_menu, scrim_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *m = kui_obj(s_menu);
    lv_obj_set_pos(m, 168, 40); lv_obj_set_size(m, 144, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(m, 16, 0); lv_obj_set_style_bg_color(m, T.sc_high, 0); lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_ver(m, 4, 0);
    lv_obj_set_flex_flow(m, LV_FLEX_FLOW_COLUMN);
    const char *lab[] = {"跳过当前阶段", "专注设置"}, *ic[] = {"skip", "tune"};
    for (int i = 0; i < 2; i++) {
        lv_obj_t *r = kui_obj(m); lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(r, lv_pct(100), 38); lv_obj_set_style_pad_hor(r, 12, 0);
        lv_obj_set_style_bg_color(r, T.on_surface, LV_STATE_PRESSED); lv_obj_set_style_bg_opa(r, 20, LV_STATE_PRESSED);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(r, 10, 0);
        kui_icon(r, ic[i], 18, T.on_surface_var); kui_label(r, lab[i], F_BODY_M, T.on_surface);
        lv_obj_add_event_cb(r, menu_pick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
}
static void pomo_create(lv_obj_t *root, void *p)
{
    (void)p;
    svc_init();
    lv_obj_t *right;
    kui_bar(root, "", &right);
    kui_ibtn(right, "more", 20, IB_PLAIN, pomo_more, NULL);
    lv_obj_t *rw = kui_obj(root);
    lv_obj_set_pos(rw, 14, 59); lv_obj_set_size(rw, 144, 144);
    s_pring = ring_create(rw, 144, 6, T.tertiary, 1.5f, 15);
    s_pk = kobi_create(root, 104);
    kobi_set_pos(s_pk, 86, 131, 1);
    /* r3.2 按原型量尺：阶段胶囊 (172,65) 高 26、圆角 13、左右 11；轮次点 x=228 起 y=75；时间 46px 字距 −1.6 起点 170、基线 140；
     * 主按钮 (172,159) 83×48，图标 20 在 (187,173)，文字 13px 基线 187；重置 (263,159) 45×48，图标 (275,173) */
    s_ph = kui_label(root, "", &kobi_font_b12, T.on_tertiary_c);
    lv_obj_set_style_bg_opa(s_ph, LV_OPA_COVER, 0); lv_obj_set_style_radius(s_ph, 13, 0);
    lv_obj_set_style_pad_hor(s_ph, 11, 0); lv_obj_set_height(s_ph, 26);
    lv_obj_set_style_pad_top(s_ph, (26 - kobi_font_b12.line_height) / 2, 0);
    lv_obj_set_pos(s_ph, 172, 65);
    s_rd = kui_obj(root); lv_obj_set_size(s_rd, LV_SIZE_CONTENT, 6); lv_obj_set_pos(s_rd, 228, 75);
    lv_obj_set_flex_flow(s_rd, LV_FLEX_FLOW_ROW); lv_obj_set_style_pad_column(s_rd, 4, 0);
    s_tm = kui_label(root, "", &kobi_font_d46, T.on_surface);
    lv_obj_set_style_text_letter_space(s_tm, -2, 0);
    kui_place_baseline(s_tm, 170, 140);
    s_pmain = xbtn(root, "play", "开始", 83, 48, true, pomo_main, &s_pmain_ic, &s_pmain_l);
    lv_obj_set_pos(s_pmain, 172, 159); lv_obj_set_layout(s_pmain, LV_LAYOUT_NONE);
    kui_icon_set(s_pmain_ic, "play", 20); lv_obj_set_pos(s_pmain_ic, 187 - 172, 173 - 159);
    lv_obj_set_style_text_font(s_pmain_l, &kobi_font_b13, 0);
    kui_place_baseline(s_pmain_l, 213 - 172, 187 - 159);
    lv_obj_t *rs = xbtn(root, "restart", NULL, 45, 48, false, pomo_reset, NULL, NULL);
    lv_obj_set_pos(rs, 263, 159); lv_obj_set_layout(rs, LV_LAYOUT_NONE);
    kui_icon_set(lv_obj_get_child(rs, 0), "restart", 20); lv_obj_set_pos(lv_obj_get_child(rs, 0), 275 - 263, 173 - 159);
    s_pomo_phase_end = pomo_phase_end;
    s_pkey = -1; s_pt = 4;
    pomo_draw(NULL);
    s_pdraw = lv_timer_create(pomo_draw, 200, NULL);
}
static void pomo_destroy(void) { lv_timer_delete(s_pdraw); ring_free(s_pring); s_pring = NULL; kobi_destroy(s_pk); s_pk = NULL; s_pomo_phase_end = NULL; menu_close(); }
const kui_page_def_t PAGE_POMO = {"pomo", pomo_create, pomo_destroy, false};

/* ================= 专注设置 ================= */
static lv_obj_t *s_pv[3];
static void ps_cb(lv_event_t *e)
{
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    static const int mn[] = {5, 1, 5}, mx[] = {60, 30, 45};
    int v = mn[k] + (mx[k] - mn[k]) * kui_slider_get(lv_event_get_target(e)) / 100;
    int *dst = k == 0 ? &PS.focus : k == 1 ? &PS.shortb : &PS.longb;
    *dst = v;
    char b[8]; snprintf(b, sizeof b, "%d", v); lv_label_set_text(s_pv[k], b);
    { lv_obj_t *u = (lv_obj_t *)lv_obj_get_user_data(s_pv[k]); if (u) { lv_obj_update_layout(s_pv[k]); lv_obj_set_x(s_pv[k], lv_obj_get_x(u) - 3 - lv_obj_get_width(s_pv[k])); } }
    if (PS.st == T_IDLE && (int)PS.ph == k) PS.remain_ms = pomo_len_ms();
    if (lv_event_get_code(e) == LV_EVENT_READY) { hal_kv_set_i32("pomo_f", PS.focus); hal_kv_set_i32("pomo_s", PS.shortb); hal_kv_set_i32("pomo_l", PS.longb); }
}
static void pset_create(lv_obj_t *root, void *p)
{
    (void)p;
    svc_init();
    kui_bar(root, "专注设置", NULL);
    /* r3.2 按原型量尺：三行行距 58.9；标签 12.5px/600 x=20 基线 64；数值 17px/600 + 「分钟」11px 右缘 300；
     * 滑条轨道 (18,79) 高 12、手柄 4×26；行间分隔线 y=100 / 159（outline-var 50%）；底注 10.5px 居中，图标 12px */
    const char *lab[] = {"专注", "短休息", "长休息"};
    int vals[] = {PS.focus, PS.shortb, PS.longb}, mn[] = {5, 1, 5}, mx[] = {60, 30, 45};
    for (int i = 0; i < 3; i++) {
        int y0 = (int)lroundf(i * 58.9f);
        lv_obj_t *l = kui_label(root, lab[i], &kobi_font_b12, T.on_surface); kui_place_baseline(l, 20, 64 + y0);
        lv_obj_t *u = kui_label(root, "分钟", &kobi_font_r11, T.on_surface_var);
        lv_obj_update_layout(u); kui_place_baseline(u, 300 - lv_obj_get_width(u), 64 + y0);
        char vb[8]; snprintf(vb, sizeof vb, "%d", vals[i]);
        s_pv[i] = kui_label(root, vb, &kobi_font_b17d, i == 0 ? T.tertiary : T.secondary);
        lv_obj_update_layout(s_pv[i]); kui_place_baseline(s_pv[i], 300 - lv_obj_get_width(u) - 3 - lv_obj_get_width(s_pv[i]), 65 + y0);
        lv_obj_set_user_data(s_pv[i], u);
        lv_obj_t *s = kui_slider(root, 284, (vals[i] - mn[i]) * 100 / (mx[i] - mn[i]), NULL, ps_cb, (void *)(intptr_t)i);
        lv_obj_set_pos(s, 18, 71 + y0); lv_obj_set_height(s, 28);
        lv_color_t a = i == 0 ? T.tertiary : T.secondary, bb = i == 0 ? T.tertiary_c : T.secondary_c;
        for (uint32_t k = 0; k < lv_obj_get_child_count(s); k++) {
            lv_obj_t *c = lv_obj_get_child(s, k);
            if (k == 0) { lv_obj_set_height(c, 12); lv_obj_set_y(c, 8); lv_obj_set_style_bg_color(c, a, 0); lv_obj_set_style_radius(c, 6, 0); }
            if (k == 1) { lv_obj_set_height(c, 12); lv_obj_set_y(c, 8); lv_obj_set_style_bg_color(c, bb, 0); lv_obj_set_style_radius(c, 6, 0); }
            if (k == 2) { lv_obj_set_y(c, 12); lv_obj_set_style_bg_color(c, a, 0); }
            if (k == 3) { lv_obj_set_height(c, 26); lv_obj_set_y(c, 1); lv_obj_set_style_bg_color(c, a, 0); }
        }
        if (i < 2) { lv_obj_t *ln = kui_obj(root); lv_obj_set_pos(ln, 18, 100 + y0); lv_obj_set_size(ln, 284, 1); lv_obj_set_style_bg_color(ln, T.outline_var, 0); lv_obj_set_style_bg_opa(ln, 128, 0); }
    }
    lv_obj_t *nt = kui_label(root, "每完成 4 轮专注，进入一次长休息", &kobi_font_r11, T.on_surface_var);
    lv_obj_update_layout(nt);
    int nw = 12 + 4 + lv_obj_get_width(nt), nx = 160 - nw / 2;
    lv_obj_t *ni = kui_icon(root, "restart", 12, T.on_surface_var); lv_obj_set_pos(ni, nx, 225);
    kui_place_baseline(nt, nx + 16, 234);
}
const kui_page_def_t PAGE_POMOSET = {"pomoSet", pset_create, NULL, false};

/* r4：语音函数调用 timer_control。kind 0 番茄钟 1 倒计时；返回状态文字（英文，给模型） */
const char *tools_voice_cmd(int kind, bool start, int minutes)
{
    if (kind == 1) {
        if (start && TS.st != T_RUN) {
            if (minutes > 0) { TS.dur = LV_MIN(minutes, TP_MAX_SEC / 60) * 60; TS.remain_ms = TS.dur * 1000; }
            else if (TS.st == T_IDLE) TS.remain_ms = TS.dur * 1000;
            TS.end_at = now_ms() + TS.remain_ms; TS.st = T_RUN;
        } else if (!start) { TS.st = T_IDLE; TS.remain_ms = TS.dur * 1000; }
    } else {
        if (start) { if (PS.st != T_RUN) pomo_start(); }
        else { PS.st = T_IDLE; PS.remain_ms = pomo_len_ms(); }
    }
    persist();
    return start ? "running" : "stopped";
}

/* r4.2：AI 工具 timer_status / pomo_status（UI 线程） */
void tools_status_json(int kind, cJSON *o)
{
    static const char *const ST[] = {"idle", "running", "paused"};
    if (kind == 1) {
        int l = timer_left_ms(); if (l < 0) l = 0;
        cJSON_AddStringToObject(o, "state", ST[TS.st]); cJSON_AddNumberToObject(o, "durationSec", TS.dur); cJSON_AddNumberToObject(o, "leftSec", (l + 999) / 1000);
    } else {
        static const char *const PH[] = {"focus", "short_break", "long_break"};
        int l = pomo_left_ms(); if (l < 0) l = 0;
        cJSON_AddStringToObject(o, "state", ST[PS.st]); cJSON_AddStringToObject(o, "phase", PH[PS.ph]); cJSON_AddNumberToObject(o, "leftSec", (l + 999) / 1000);
        cJSON_AddNumberToObject(o, "roundsDone", PS.done); cJSON_AddNumberToObject(o, "focusMin", PS.focus);
    }
}
