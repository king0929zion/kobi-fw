/* 时钟：只保留简约数字样式（24h、不显示秒、冒号轻微呼吸）。左 40% Kobi */
#include "kui.h"
#include "kapi.h"
extern kapi_ext_t g_ext;
#include <stdio.h>
#include <string.h>
#include <math.h>

static lv_obj_t *s_h, *s_m, *s_col, *s_d, *s_w, *s_s;
static kobi_t *s_k;
static lv_timer_t *s_t;
static const char *WEEK[] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};

static void draw(lv_timer_t *t)
{
    (void)t;
    struct tm tm; hal_time_now(&tm);
    char b[24];
    /* r4.0：12/24 小时制、秒、日期、星期按设置（默认与原型一致：24h、无秒、显示日期和星期） */
    int hh = tm.tm_hour; if (g_ext.hour12) { hh %= 12; if (!hh) hh = 12; }
    snprintf(b, sizeof b, "%02d", hh); lv_label_set_text(s_h, b);
    snprintf(b, sizeof b, "%02d", tm.tm_min); lv_label_set_text(s_m, b);
    if (s_s) { snprintf(b, sizeof b, "%02d", tm.tm_sec); lv_label_set_text(s_s, b); }
    if (g_ext.show_date) snprintf(b, sizeof b, "%d月%d日", tm.tm_mon + 1, tm.tm_mday); else b[0] = 0;
    lv_label_set_text(s_d, b);
    char wk[32]; snprintf(wk, sizeof wk, "%s%s%s", g_ext.show_week ? WEEK[tm.tm_wday % 7] : "", g_ext.hour12 && g_ext.show_week ? " " : "", g_ext.hour12 ? (tm.tm_hour < 12 ? "上午" : "下午") : "");
    lv_label_set_text(s_w, wk);
    lv_obj_update_layout(s_d);
    lv_obj_set_x(s_w, g_ext.show_date ? lv_obj_get_x(s_d) + lv_obj_get_width(s_d) + 8 : lv_obj_get_x(s_d));
    /* 冒号呼吸（2s 周期）；截图对照模式与原型 ?shoot=1 一样不呼吸 */
    float ph = (lv_tick_get() % 2000) / 2000.f;
    lv_obj_set_style_text_opa(s_col, kui_shoot_mode ? LV_OPA_COVER : (lv_opa_t)(255 * (.55f + .45f * (.5f + .5f * cosf(ph * 6.2832f)))), 0);
    kui_user_activity();   /* 时钟页保持常亮 */
}
static void back_cb(lv_event_t *e) { (void)e; nav_back(); }
extern const kui_page_def_t PAGE_ALARMS;
static void alarm_cb(lv_event_t *e) { (void)e; nav_go(&PAGE_ALARMS, NULL, VIA_SUB); }
void clock_settings_changed(void) { if (!strcmp(nav_top_id(), "clock")) nav_rebuild(); }
static void create(lv_obj_t *root, void *param)
{
    (void)param;
    s_k = kobi_create(root, 118);
    kobi_set_pos(s_k, 66, 124, 1);
    lv_obj_t *bk = kui_ibtn(root, "back", 22, IB_PLAIN, back_cb, NULL);
    lv_obj_set_pos(bk, 4, 4);
    /* r3.2 按原型量尺（sim/proto_rects.py clock）：62px DejaVu Sans 常规体、字距 −2.2≈−2，时 x=134、基线 128；
     * 冒号 .3em 宽（18.6px）居中、上移 .06em、主题色；分 x=228；日期 15px（600 / 400）x=137、基线 162、间距 8 */
    s_h = kui_label(root, "00", &kobi_font_d62, T.on_surface);
    lv_obj_set_style_text_letter_space(s_h, -2, 0);
    kui_place_baseline(s_h, 134, 128);
    s_col = kui_label(root, ":", &kobi_font_d62, T.primary);
    lv_obj_set_width(s_col, 19); lv_obj_set_style_text_align(s_col, LV_TEXT_ALIGN_CENTER, 0);
    kui_place_baseline(s_col, 210, 125);
    s_m = kui_label(root, "00", &kobi_font_d62, T.on_surface);
    lv_obj_set_style_text_letter_space(s_m, -2, 0);
    kui_place_baseline(s_m, 228, 128);
    s_d = kui_label(root, "", &kobi_font_b15, T.on_surface);
    kui_place_baseline(s_d, 138, 162);
    s_w = kui_label(root, "", &kobi_font_r15, T.on_surface_var);
    kui_place_baseline(s_w, 206, 162);
    /* 秒：放在日期行右端（与分钟右缘对齐），不挤大号时间 */
    if (g_ext.show_sec) { s_s = kui_label(root, "00", &kobi_font_b15, T.on_surface_var); lv_obj_set_width(s_s, 40); lv_obj_set_style_text_align(s_s, LV_TEXT_ALIGN_RIGHT, 0); kui_place_baseline(s_s, 258, 162); }
    /* r4.0 闹钟最小入口：有闹钟时右上角出现闹钟按钮；长按时间也能进入（没有闹钟时可从这里新建） */
    extern const kui_page_def_t PAGE_ALARMS;
    if (kapi_alarm_count() > 0) { lv_obj_t *ab = kui_ibtn(root, "bell", 20, IB_PLAIN, alarm_cb, NULL); lv_obj_set_pos(ab, 320 - 44, 4); }
    lv_obj_add_flag(s_h, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_event_cb(s_h, alarm_cb, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_flag(s_m, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_event_cb(s_m, alarm_cb, LV_EVENT_LONG_PRESSED, NULL);
    draw(NULL);
    s_t = lv_timer_create(draw, 100, NULL);
}
static void destroy(void) { lv_timer_delete(s_t); s_t = NULL; kobi_destroy(s_k); s_k = NULL; s_s = NULL; }
const kui_page_def_t PAGE_CLOCK = {"clock", create, destroy, false};
