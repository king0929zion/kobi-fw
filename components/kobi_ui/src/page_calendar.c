/* 日历（原型 pages-apps.js calendar/eventEdit）：月历（周一开头）、公历节日、日程圆点、切月 / 回到今天、
 * 日程编辑（日期和时间滚轮、提醒、重复），到时间发系统通知。数据：<数据目录>/events.json */
#include "kui.h"
#include "kapi.h"
#include "kobi_r41.h"
#include "cJSON.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

typedef sch_ev_t ev_t;   /* r3：日程逻辑移到 kobi_core（sch_*），主机测试覆盖 */
static ev_t E[SCH_MAX]; static int NE; static bool s_loaded, s_corrupt; static char *s_bad;   /* s_bad：校验不通过的条目原样保留在档里 */
static const struct { int m, d; const char *n; } FEST[] = {
    {1, 1, "元旦"}, {2, 14, "情人节"}, {3, 8, "妇女节"}, {3, 12, "植树节"}, {4, 1, "愚人节"}, {5, 1, "劳动节"}, {5, 4, "青年节"},
    {6, 1, "儿童节"}, {7, 1, "建党节"}, {8, 1, "建军节"}, {9, 10, "教师节"}, {10, 1, "国庆节"}, {12, 24, "平安夜"}, {12, 25, "圣诞节"}};
static const char *fest(int m, int d) { for (unsigned i = 0; i < sizeof FEST / sizeof FEST[0]; i++) if (FEST[i].m == m && FEST[i].d == d) return FEST[i].n; return NULL; }
static const int REM_V[] = {-1, 0, 5, 10, 15, 30, 60};
static const char *REM_L[] = {"不提醒", "准时", "提前 5 分钟", "提前 10 分钟", "提前 15 分钟", "提前 30 分钟", "提前 1 小时"};
static const char *REP_L[] = {"不重复", "每天", "每周", "每月"};
static const char *WD[] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};

static int dim(int y, int m) { return sch_dim(y, m); }
static int wday(int y, int m, int d) { return sch_wday(y, m, d); }
static bool ev_write(void)
{
    if (s_corrupt) return false;
    char *s = sch_to_json(E, NE, s_bad);
    bool ok = s && kui_save_file("events.json", s);
    free(s);
    return ok;
}
static void ev_save(void)
{
    if (s_corrupt) { kui_toast("日程文件损坏，已停止保存以保护原档"); return; }
    if (ev_write()) kapi_touch("calendar");   /* r4.0：设备上改了日程 → 推给 App */
}
static void ev_load(void)
{
    if (s_loaded) return;
    s_loaded = true;
    char *s = kui_load_file("events.json", 256 * 1024, &s_corrupt);
    if (!s) {
        if (kui_demo_on()) {   /* 05：演示数据；r3.2 与原型 CalSvc.init 一致：今天 15:00 每周「项目周会」提前 15 分钟提醒 + 后天 18:30「取快递」 */
            struct tm t; hal_time_now(&t);
            E[0] = (ev_t){1, "项目周会", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, 15, 0, 15, 2, 0};
            struct tm t2 = t; t2.tm_mday += 2; t2.tm_hour = 12; mktime(&t2);
            E[1] = (ev_t){2, "取快递", t2.tm_year + 1900, t2.tm_mon + 1, t2.tm_mday, 18, 30, 0, 0, 0};
            NE = 2;
        }
        return;
    }
    int nb = 0; free(s_bad); s_bad = NULL;
    NE = sch_parse(s, E, SCH_MAX, &s_bad, &nb);
    free(s);
    if (NE < 0) { NE = 0; s_corrupt = true; }
    if (nb) { char m[48]; snprintf(m, sizeof m, "有 %d 条日程数据损坏，已隔离", nb); kui_toast(m); }
}
void calendar_reload(void) { s_loaded = false; s_corrupt = false; NE = 0; ev_load(); }
static bool on_day(const ev_t *e, int y, int m, int d) { return sch_on_day(e, y, m, d); }
static int64_t now_min(void) { struct tm n; hal_time_now(&n); return sch_min(n.tm_year + 1900, n.tm_mon + 1, n.tm_mday, n.tm_hour, n.tm_min); }

/* 提醒检查（每 20 秒） */
static void remind_tick(lv_timer_t *t)
{
    (void)t;
    ev_load();
    if (!hal_time_source() || s_corrupt) return;
    int64_t now = now_min();
    /* Commit all occurrence keys before ringing or pushing an event. Retry
       on storage failure instead of creating duplicates on each boot/poll. */
    int64_t old_fired[SCH_MAX];
    uint8_t old_fk[SCH_MAX], pending[SCH_MAX] = {0};
    bool dirty = false;
    for (int i = 0; i < NE; i++) {
        ev_t *e = &E[i];
        int kind; int64_t o = sch_check(e, now, &kind);   /* 18：按每次发生的完整时间计算；r4.1：关机跨过窗口的补报 / 记错过 */
        if (o < 0) continue;
        old_fired[i] = e->fired; old_fk[i] = e->fk; pending[i] = kind;
        e->fired = o; e->fk = kind; dirty = true;
    }
    if (!dirty) return;
    if (!ev_write()) {
        for (int i = 0; i < NE; i++) if (pending[i]) { E[i].fired = old_fired[i]; E[i].fk = old_fk[i]; }
        return;
    }
    for (int i = 0; i < NE; i++) if (pending[i]) {
        ev_t *e = &E[i];
        int kind = pending[i]; int64_t o = e->fired;
        char txt[64];
        if (kind == SCH_FK_ON_TIME) { snprintf(txt, sizeof txt, "%02d:%02d %s", e->hh, e->mm, o > now ? "即将开始" : "现在开始"); kui_remind("cal", e->title, txt, "eventEdit", e->id); }   /* r4.0：sched.remindWay */
        else if (kind == SCH_FK_LATE) { snprintf(txt, sizeof txt, "%02d:%02d 已过 %d 分钟（补报）", e->hh, e->mm, (int)(now - o)); kui_remind("cal", e->title, txt, "eventEdit", e->id); }
        else { extern void notif_add2(const char *, const char *, const char *, const char *, int); snprintf(txt, sizeof txt, "错过提醒 · %02d:%02d", e->hh, e->mm); notif_add2("cal", e->title, txt, "eventEdit", e->id); }   /* 太久了：只记一条，不响不弹 */
        { cJSON *d = cJSON_CreateObject(); cJSON_AddNumberToObject(d, "id", e->id); cJSON_AddStringToObject(d, "title", e->title);
          static const char *const R[] = {"", "fired", "late", "missed"}; cJSON_AddStringToObject(d, "result", R[kind]); cJSON_AddNumberToObject(d, "late", (double)(now > o ? now - o : 0));
          kapi_emit("calendar.remind", d); }
    }
    kapi_touch("calendar");
}
void calendar_service_start(void) { static lv_timer_t *t; if (!t) t = lv_timer_create(remind_tick, 20000, NULL); }
void calendar_remind_check(void) { remind_tick(NULL); }   /* 模拟器 /__sim/remind：立即检查一次（不等 20 秒） */

/* ---------------- 月历 ---------------- */
static int vy, vm, sy, sm, sd;
static lv_obj_t *s_root, *s_title, *s_grid, *s_evs;
static void cal_draw(void);
static void day_cb(lv_event_t *e) { int d = (int)(intptr_t)lv_event_get_user_data(e); sy = vy; sm = vm; sd = d; cal_draw(); }
static void ev_cb(lv_event_t *e) { nav_go(&PAGE_EVENT_EDIT, lv_event_get_user_data(e), VIA_SUB); }
static void cal_draw(void)
{
    char b[48];
    snprintf(b, sizeof b, "%d年%d月", vy, vm); lv_label_set_text(s_title, b);
    lv_obj_clean(s_grid);
    struct tm t; hal_time_now(&t);
    int ty = t.tm_year + 1900, tm_ = t.tm_mon + 1, td = t.tm_mday;
    int first = (wday(vy, vm, 1) + 6) % 7, days = dim(vy, vm), rows = (first + days + 6) / 7;
    /* r3.2：原型量尺——列宽 304/7（小数）、行距 28.8、日期圆 24、事件点在圆顶下 21.4 */
    float rhf = rows > 5 ? 146.f / rows : 28.8f; int rh = (int)rhf;
    for (int i = 0; i < rows * 7; i++) {
        int dn = i - first + 1;
        if (dn < 1 || dn > days) continue;
        lv_obj_t *c = kui_obj(s_grid);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        int x0 = (int)((i % 7) * 304.f / 7 + .5f), x1 = (int)((i % 7 + 1) * 304.f / 7 + .5f), y0 = (int)((i / 7) * rhf + 1.4f + .5f);
        lv_obj_set_pos(c, x0, y0); lv_obj_set_size(c, x1 - x0, rh);
        bool sel = vy == sy && vm == sm && dn == sd, isT = vy == ty && vm == tm_ && dn == td;
        const char *f = fest(vm, dn);
        int cs = rh - 2 < 24 ? rh - 2 : 24;
        lv_obj_t *n = kui_obj(c); lv_obj_set_size(n, cs, cs); lv_obj_align(n, LV_ALIGN_TOP_MID, 0, 0);
        lv_obj_set_style_radius(n, cs / 2, 0);
        if (sel) { lv_obj_set_style_bg_color(n, T.primary, 0); lv_obj_set_style_bg_opa(n, LV_OPA_COVER, 0); }
        else if (isT) { lv_obj_set_style_border_width(n, 1, 0); lv_obj_set_style_border_color(n, T.primary, 0); }
        snprintf(b, sizeof b, "%d", dn);
        lv_obj_t *l = kui_label(n, b, (sel || isT) ? &kobi_font_b12 : F_BODY_M, sel ? T.on_primary : isT ? T.primary : f ? T.tertiary : T.on_surface);
        lv_obj_center(l);
        bool has = false;
        for (int k = 0; k < NE && !has; k++) has = on_day(&E[k], vy, vm, dn);
        if (has) { lv_obj_t *dot = kui_obj(c); lv_obj_set_size(dot, 4, 4); lv_obj_set_style_radius(dot, 2, 0); lv_obj_set_style_bg_color(dot, sel ? T.primary : T.secondary, 0); lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0); lv_obj_align(dot, LV_ALIGN_TOP_MID, 0, cs - 2); }
        lv_obj_add_event_cb(c, day_cb, LV_EVENT_CLICKED, (void *)(intptr_t)dn);
    }
    lv_obj_clean(s_evs);
    const char *f = fest(sm, sd);
    if (f) { lv_obj_t *r = kui_obj(s_evs); lv_obj_set_size(r, lv_pct(100), 20); lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW); lv_obj_set_style_pad_left(r, 8, 0); lv_obj_set_style_pad_column(r, 8, 0);
        kui_icon(r, "star", 16, T.tertiary); kui_label(r, f, &kobi_font_b12, T.tertiary); }
    for (int k = 0; k < NE; k++) {
        if (!on_day(&E[k], sy, sm, sd)) continue;
        lv_obj_t *r = kui_obj(s_evs); lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(r, lv_pct(100), 32);
        lv_obj_set_style_radius(r, 10, 0); lv_obj_set_style_bg_color(r, T.sc_low, 0); lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_hor(r, 8, 0);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(r, 8, 0);
        lv_obj_t *bar = kui_obj(r); lv_obj_set_size(bar, 3, 12); lv_obj_set_style_radius(bar, 2, 0); lv_obj_set_style_bg_color(bar, T.primary, 0); lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        snprintf(b, sizeof b, "%02d:%02d", E[k].hh, E[k].mm);
        kui_label(r, b, F_BODY_S, T.on_surface_var);
        lv_obj_t *tl = kui_label(r, E[k].title, F_BODY_M, T.on_surface); lv_obj_set_flex_grow(tl, 1); lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT);
        if (E[k].remind >= 0) { lv_obj_t *bi = kui_icon(r, "bell", 12, T.on_surface); lv_obj_set_style_image_opa(bi, 128, 0); }
        lv_obj_add_event_cb(r, ev_cb, LV_EVENT_CLICKED, (void *)(intptr_t)E[k].id);
    }
}
static void shift(int n) { vm += n; while (vm < 1) { vm += 12; vy--; } while (vm > 12) { vm -= 12; vy++; } cal_draw(); }
static void prev_cb(lv_event_t *e) { (void)e; shift(-1); }
static void next_cb(lv_event_t *e) { (void)e; shift(1); }
static void today_cb(lv_event_t *e) { (void)e; struct tm t; hal_time_now(&t); vy = sy = t.tm_year + 1900; vm = sm = t.tm_mon + 1; sd = t.tm_mday; cal_draw(); }
static void add_cb(lv_event_t *e) { (void)e; nav_go(&PAGE_EVENT_EDIT, (void *)0, VIA_SUB); }
static lv_point_t s_p0;
static void swipe(lv_event_t *e)
{
    lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) s_p0 = p;
    else { int dx = p.x - s_p0.x; if (LV_ABS(dx) > 40) shift(dx < 0 ? 1 : -1); }
}
static void cal_create(lv_obj_t *root, void *p)
{
    (void)p;
    ev_load(); calendar_service_start();
    s_root = root;
    if (!vy) { struct tm t; hal_time_now(&t); vy = sy = t.tm_year + 1900; vm = sm = t.tm_mon + 1; sd = t.tm_mday; }
    lv_obj_t *right;
    lv_obj_t *bar = kui_bar(root, "", &right);
    s_title = lv_obj_get_child(bar, 1);
    lv_obj_t *b;
    b = kui_ibtn(right, "chevl", 20, IB_PLAIN, prev_cb, NULL); lv_obj_set_size(b, 32, 32);
    b = kui_ibtn(right, "chev", 20, IB_PLAIN, next_cb, NULL); lv_obj_set_size(b, 32, 32);
    b = kui_ibtn(right, "today", 18, IB_PLAIN, today_cb, NULL); lv_obj_set_size(b, 32, 32);
    b = kui_ibtn(right, "add", 20, IB_PLAIN, add_cb, NULL); lv_obj_set_size(b, 32, 32);
    lv_obj_t *wk = kui_obj(root); lv_obj_set_pos(wk, 8, 38); lv_obj_set_size(wk, 304, 14);
    const char *W[] = {"一", "二", "三", "四", "五", "六", "日"};
    for (int i = 0; i < 7; i++) { lv_obj_t *l = kui_label(wk, W[i], &kobi_font_b10, T.on_surface_var); int x0 = (int)(i * 304.f / 7 + .5f); lv_obj_set_width(l, (int)((i + 1) * 304.f / 7 + .5f) - x0); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_x(l, x0); }
    s_grid = kui_obj(root); lv_obj_set_pos(s_grid, 8, 53); lv_obj_set_size(s_grid, 304, 146);
    lv_obj_add_flag(s_grid, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_grid, swipe, LV_EVENT_PRESSED, NULL); lv_obj_add_event_cb(s_grid, swipe, LV_EVENT_RELEASED, NULL);
    s_evs = lv_obj_create(root); lv_obj_remove_style_all(s_evs);
    lv_obj_set_pos(s_evs, 8, 198); lv_obj_set_size(s_evs, 304, 40);
    lv_obj_set_flex_flow(s_evs, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(s_evs, 2, 0);
    lv_obj_set_scrollbar_mode(s_evs, LV_SCROLLBAR_MODE_OFF);
    cal_draw();
}
static void cal_destroy(void) { s_root = s_grid = s_evs = s_title = NULL; }
const kui_page_def_t PAGE_CALENDAR = {"calendar", cal_create, cal_destroy, false};

/* ---------------- 日程编辑 ---------------- */
static ev_t s_ev; static bool s_new; static lv_obj_t *s_eb;
static char s_pending_title[64];
void calendar_new_with_title(const char *title) { snprintf(s_pending_title, sizeof s_pending_title, "%s", title ? title : ""); nav_go(&PAGE_EVENT_EDIT, (void *)0, VIA_SUB); }
static void ed_draw(void);
static void title_done(const char *t, void *ud) { (void)ud; if (t) snprintf(s_ev.title, sizeof s_ev.title, "%s", t); if (s_eb) ed_draw(); }
static void f_title(lv_event_t *e) { (void)e; kui_keyboard_open("日程名称", s_ev.title, false, title_done, NULL); }
/* 滚轮对话框 */
static lv_obj_t *s_dlg, *s_r1, *s_r2, *s_r3; static int s_dlg_kind, s_ylo = 2025;
static char *mkopts(int a, int b, const char *suf, int step)
{
    char *o = (char *)malloc(16 * ((b - a) / step + 1)), *p = o;
    for (int i = a; i <= b; i += step) p += sprintf(p, "%s%02d%s", i == a ? "" : "\n", i, suf);
    return o;
}
static lv_obj_t *wheel(lv_obj_t *p, const char *opts, int sel, int w)
{
    lv_obj_t *r = lv_roller_create(p);
    lv_roller_set_options(r, opts, LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(r, 3);
    lv_roller_set_selected(r, sel, LV_ANIM_OFF);
    lv_obj_set_width(r, w);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(r, 0, 0);
    lv_obj_set_style_text_font(r, &kobi_font_r13, 0); lv_obj_set_style_text_color(r, T.on_surface_var, 0);
    lv_obj_set_style_text_align(r, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(r, T.primary_c, LV_PART_SELECTED); lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_PART_SELECTED);
    lv_obj_set_style_radius(r, 12, LV_PART_SELECTED);
    lv_obj_set_style_text_color(r, T.on_primary_c, LV_PART_SELECTED);
    return r;
}
static void dlg_btn(lv_event_t *e)
{
    bool ok = lv_event_get_user_data(e) != NULL;
    if (ok) {
        if (s_dlg_kind == 0) {
            s_ev.y = s_ylo + lv_roller_get_selected(s_r1); s_ev.m = 1 + lv_roller_get_selected(s_r2); s_ev.d = 1 + lv_roller_get_selected(s_r3);
            if (s_ev.d > dim(s_ev.y, s_ev.m)) s_ev.d = dim(s_ev.y, s_ev.m);
        } else { s_ev.hh = lv_roller_get_selected(s_r1); s_ev.mm = lv_roller_get_selected(s_r2); }
    }
    lv_obj_delete(s_dlg); s_dlg = NULL;
    if (s_eb) ed_draw();
}
/* 第 3 节：年份范围随当前年滚动；月份或年份改变时日滚轮立即更新天数（闰年 2 月 29 日） */
static void day_refresh(lv_event_t *e)
{
    (void)e;
    int y = s_ylo + lv_roller_get_selected(s_r1), m = 1 + lv_roller_get_selected(s_r2), cur = lv_roller_get_selected(s_r3);
    char *o = mkopts(1, dim(y, m), "日", 1); lv_roller_set_options(s_r3, o, LV_ROLLER_MODE_NORMAL); free(o);
    lv_roller_set_selected(s_r3, LV_MIN(cur, dim(y, m) - 1), LV_ANIM_OFF);
}
static void open_dlg(int kind)
{
    s_dlg_kind = kind;
    s_dlg = kui_obj(nav_overlay()); lv_obj_set_size(s_dlg, 320, 240); lv_obj_add_flag(s_dlg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(s_dlg, lv_color_hex(0x120C1E), 0); lv_obj_set_style_bg_opa(s_dlg, T.dark ? 140 : 97, 0);
    lv_obj_t *d = kui_obj(s_dlg); lv_obj_set_size(d, 260, LV_SIZE_CONTENT); lv_obj_center(d);
    lv_obj_set_style_bg_color(d, T.sc_high, 0); lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0); lv_obj_set_style_radius(d, 24, 0);
    lv_obj_set_style_pad_all(d, 14, 0); lv_obj_set_flex_flow(d, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(d, 6, 0);
    kui_label(d, kind == 0 ? "日期" : "时间", F_TITLE_M, T.on_surface);
    lv_obj_t *row = kui_obj(d); lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    char *o1, *o2, *o3;
    if (kind == 0) {
        struct tm t; hal_time_now(&t); int yhi; sch_year_range(t.tm_year + 1900, &s_ylo, &yhi);
        if (s_ev.y < s_ylo) s_ylo = s_ev.y;
        if (s_ev.y > yhi) yhi = s_ev.y;
        o1 = mkopts(s_ylo, yhi, "", 1); o2 = mkopts(1, 12, "月", 1); o3 = mkopts(1, dim(s_ev.y, s_ev.m), "日", 1);
        s_r1 = wheel(row, o1, s_ev.y - s_ylo, 76); s_r2 = wheel(row, o2, s_ev.m - 1, 70); s_r3 = wheel(row, o3, s_ev.d - 1, 70);
        lv_obj_add_event_cb(s_r1, day_refresh, LV_EVENT_VALUE_CHANGED, NULL); lv_obj_add_event_cb(s_r2, day_refresh, LV_EVENT_VALUE_CHANGED, NULL);
        free(o3);
    } else {
        o1 = mkopts(0, 23, "", 1); o2 = mkopts(0, 59, "", 1);   /* 分钟逐分可选 */
        s_r1 = wheel(row, o1, s_ev.hh, 80); s_r2 = wheel(row, o2, s_ev.mm, 80);
    }
    free(o1); free(o2);
    lv_obj_t *br = kui_obj(d); lv_obj_set_size(br, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(br, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(br, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    kui_btn(br, NULL, "取消", BTN_TEXT, dlg_btn, NULL);
    kui_btn(br, NULL, "确定", BTN_PTONAL, dlg_btn, (void *)1);
}
static void f_date(lv_event_t *e) { (void)e; open_dlg(0); }
static void f_time(lv_event_t *e) { (void)e; open_dlg(1); }
static void rem_pick(int k, void *ud) { (void)ud; s_ev.remind = REM_V[k]; ed_draw(); }
static void rep_pick(int k, void *ud) { (void)ud; s_ev.repeat = k; ed_draw(); }
static void f_rem(lv_event_t *e) { (void)e; kui_menu(170, 12, REM_L, NULL, 7, -1, rem_pick, NULL); }
static void f_rep(lv_event_t *e) { (void)e; kui_menu(170, 120, REP_L, NULL, 4, -1, rep_pick, NULL); }
static void save_cb(lv_event_t *e)
{
    (void)e;
    if (!s_ev.title[0]) { f_title(NULL); return; }
    if (!sch_valid(&s_ev)) { kui_toast("日期或时间无效"); return; }
    int i; for (i = 0; i < NE; i++) if (E[i].id == s_ev.id) break;
    if (i == NE) { if (NE >= SCH_MAX) { kui_toast("日程已满"); return; } NE++; E[i] = s_ev; E[i].fired = now_min(); E[i].fk = 0; }   /* r4.1：新建前的发生不算「错过」 */
    else { sch_edit_apply(&E[i], &s_ev); if (!E[i].fired) E[i].fired = now_min(); }   /* 改时间/日期/重复/提醒 → 重新计；只改标题保留 */
    ev_save();
    sy = s_ev.y; sm = s_ev.m; sd = s_ev.d; vy = sy; vm = sm;
    nav_back();
}
static void del_yes(bool y, void *ud)
{
    (void)ud; if (!y) return;
    for (int i = 0; i < NE; i++) if (E[i].id == s_ev.id) { memmove(&E[i], &E[i + 1], sizeof(ev_t) * (NE - i - 1)); NE--; break; }
    ev_save(); nav_back();
}
static void del_cb(lv_event_t *e) { (void)e; kui_confirm("删除这个日程？", "", "删除", true, del_yes, NULL); }
static lv_obj_t *field(lv_obj_t *p, const char *icon, const char *lb, const char *v, bool ph, lv_event_cb_t cb)
{
    lv_obj_t *f = kui_obj(p); lv_obj_add_flag(f, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_height(f, 40);
    lv_obj_set_style_radius(f, 12, 0); lv_obj_set_style_bg_color(f, T.sc_high, 0); lv_obj_set_style_bg_opa(f, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(f, 10, 0);
    lv_obj_set_flex_flow(f, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(f, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(f, 8, 0);
    if (icon) kui_icon(f, icon, 18, T.on_surface_var);
    lv_obj_t *c = kui_obj(f); lv_obj_set_size(c, LV_SIZE_CONTENT, LV_SIZE_CONTENT); lv_obj_set_flex_grow(c, 1);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    kui_label(c, lb, &kobi_font_b10, T.on_surface_var);
    lv_obj_t *vl = kui_label(c, v, F_BODY_L, T.on_surface);
    lv_obj_set_style_margin_top(vl, 1, 0);
    if (ph) lv_obj_set_style_text_opa(vl, 140, 0);
    lv_obj_add_event_cb(f, cb, LV_EVENT_CLICKED, NULL);
    return f;
}
static void ed_draw(void)
{
    lv_obj_clean(s_eb);
    lv_obj_t *t = field(s_eb, NULL, "名称", s_ev.title[0] ? s_ev.title : "日程名称", !s_ev.title[0], f_title);
    lv_obj_set_width(t, lv_pct(100));
    lv_obj_t *row = kui_obj(s_eb); lv_obj_set_size(row, lv_pct(100), 40);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW); lv_obj_set_style_pad_column(row, 6, 0);
    char b[40]; snprintf(b, sizeof b, "%d月%d日 %s", s_ev.m, s_ev.d, WD[wday(s_ev.y, s_ev.m, s_ev.d)]);
    lv_obj_t *fd = field(row, "cal", "日期", b, false, f_date); lv_obj_set_flex_grow(fd, 6);
    snprintf(b, sizeof b, "%02d:%02d", s_ev.hh, s_ev.mm);
    lv_obj_t *ft = field(row, "clock", "时间", b, false, f_time); lv_obj_set_flex_grow(ft, 5);
    int ri = 0; for (int i = 0; i < 7; i++) if (REM_V[i] == s_ev.remind) ri = i;
    lv_obj_t *r1 = kui_row(s_eb, "bell", "提醒", REM_L[ri], false, f_rem, NULL); lv_obj_set_style_radius(r1, 16, 0);
    lv_obj_t *r2 = kui_row(s_eb, "refresh", "重复", REP_L[s_ev.repeat], false, f_rep, NULL); lv_obj_set_style_radius(r2, 16, 0);
    lv_obj_set_style_margin_top(r2, -4, 0);   /* 原型：提醒/重复两行间距 2px */
}
static void ed_create(lv_obj_t *root, void *p)
{
    ev_load();
    int id = (int)(intptr_t)p;
    s_new = true;
    for (int i = 0; i < NE; i++) if (E[i].id == id && id) { s_ev = E[i]; s_new = false; }
    if (s_new) {
        int mx = 0; for (int i = 0; i < NE; i++) if (E[i].id > mx) mx = E[i].id;
        struct tm t; hal_time_now(&t);
        /* r4.1（评审 2·日程）：当天新建按完整时间 +1 小时（23:40 → 次日 00:00）；明确选了别的日期就保留该日期；
         * 提醒默认值用设置 sched.remindLead（之前固定 15 分钟） */
        extern kapi_ext_t g_ext;
        sch_new_default(&t, sy, sm, sd, g_ext.remind_lead, &s_ev);
        s_ev.id = mx + 1;
        if (s_pending_title[0]) { snprintf(s_ev.title, sizeof s_ev.title, "%s", s_pending_title); s_pending_title[0] = 0; }
    }
    lv_obj_t *right;
    kui_bar(root, s_new ? "新日程" : "编辑日程", &right);
    if (!s_new) kui_ibtn(right, "del", 20, IB_PLAIN, del_cb, NULL);
    kui_ibtn(right, "check", 20, IB_FILLED, save_cb, NULL);
    s_eb = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(s_eb, 12, 0); lv_obj_set_style_pad_row(s_eb, 6, 0); lv_obj_set_style_pad_top(s_eb, 2, 0);
    ed_draw();
}
static void ed_destroy(void) { s_eb = NULL; if (s_dlg) { lv_obj_delete(s_dlg); s_dlg = NULL; } }
const kui_page_def_t PAGE_EVENT_EDIT = {"eventEdit", ed_create, ed_destroy, false};
