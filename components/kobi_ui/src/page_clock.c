/* 时钟：只保留简约数字样式（24h、不显示秒、冒号轻微呼吸）。左 40% Kobi */
#include "kui.h"
#include <stdio.h>
#include <math.h>

static lv_obj_t *s_h, *s_m, *s_col, *s_d, *s_w;
static kobi_t *s_k;
static lv_timer_t *s_t;
static const char *WEEK[] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};

static void draw(lv_timer_t *t)
{
    (void)t;
    struct tm tm; hal_time_now(&tm);
    char b[24];
    snprintf(b, sizeof b, "%02d", tm.tm_hour); lv_label_set_text(s_h, b);
    snprintf(b, sizeof b, "%02d", tm.tm_min); lv_label_set_text(s_m, b);
    snprintf(b, sizeof b, "%d月%d日", tm.tm_mon + 1, tm.tm_mday); lv_label_set_text(s_d, b);
    lv_label_set_text(s_w, WEEK[tm.tm_wday % 7]);
    /* 冒号呼吸（2s 周期） */
    float ph = (lv_tick_get() % 2000) / 2000.f;
    lv_obj_set_style_text_opa(s_col, (lv_opa_t)(255 * (.55f + .45f * (.5f + .5f * cosf(ph * 6.2832f)))), 0);
    kui_user_activity();   /* 时钟页保持常亮 */
}
static void back_cb(lv_event_t *e) { (void)e; nav_back(); }
static void create(lv_obj_t *root, void *param)
{
    (void)param;
    s_k = kobi_create(root, 118);
    kobi_set_pos(s_k, 66, 124, 1);
    lv_obj_t *bk = kui_ibtn(root, "back", 22, IB_PLAIN, back_cb, NULL);
    lv_obj_set_pos(bk, 4, 4);
    lv_obj_t *col = kui_obj(root);
    lv_obj_set_pos(col, 134, 0); lv_obj_set_size(col, 320 - 134 - 14, 240);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_top(col, 4, 0);
    lv_obj_t *row = kui_obj(col);
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    s_h = kui_label(row, "00", &kobi_font_l76, T.on_surface);
    s_col = kui_label(row, ":", &kobi_font_d62, T.primary);
    lv_obj_set_style_translate_y(s_col, -4, 0);
    s_m = kui_label(row, "00", &kobi_font_l76, T.on_surface);
    lv_obj_set_style_text_letter_space(s_h, -4, 0); lv_obj_set_style_text_letter_space(s_m, -4, 0);
    lv_obj_t *dr = kui_obj(col);
    lv_obj_set_size(dr, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(dr, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(dr, 8, 0);
    lv_obj_set_style_pad_left(dr, 3, 0);
    lv_obj_set_style_pad_top(dr, 4, 0);
    s_d = kui_label(dr, "", F_TITLE_M, T.on_surface);
    s_w = kui_label(dr, "", F_BODY_L, T.on_surface_var);
    draw(NULL);
    s_t = lv_timer_create(draw, 100, NULL);
}
static void destroy(void) { lv_timer_delete(s_t); s_t = NULL; kobi_destroy(s_k); s_k = NULL; }
const kui_page_def_t PAGE_CLOCK = {"clock", create, destroy, false};
