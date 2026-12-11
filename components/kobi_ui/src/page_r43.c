/* Kobi OS r4.3 设置页：人设与称呼（设置 › 个性化）、息屏与夜间（设置 › 显示与声音）。
 * 与其他设置页同一套控件（kui_row / kui_switch / kui_seg / kui_slider），无阴影。改动立即保存并推 settings.changed（kapi_sync）。 */
#include "kui.h"
#include "kapi.h"
#include "kr43.h"
#include <string.h>
#include <stdio.h>

extern kapi_ext_t g_ext;
extern const kui_page_def_t PAGE_PERSONA;
static void save(void) { kapi_ext_save(&g_ext, kui_kv()); kapi_sync("device"); }
static lv_obj_t *pad_box(lv_obj_t *b) { lv_obj_t *w = kui_obj(b); lv_obj_set_size(w, lv_pct(100), LV_SIZE_CONTENT); lv_obj_set_style_pad_hor(w, 12, 0); return w; }

/* ---------------- 人设与称呼 ---------------- */
static lv_obj_t *s_pb;
static void pc_draw(void);
static const char *const STYLES[] = {"自然", "简短", "俏皮", "正式", "古风"};
static const char *const MOODLV[] = {"淡定", "适中", "丰富"};
static void style_cb(int i) { g_ext.speech_style = i; save(); }
static void moodlv_cb(int i) { g_ext.mood_level = i; save(); }
static void call_done(const char *t, void *ud)
{
    (void)ud;
    if (t) { char c[40]; if (kpersona_call_valid(t, c, sizeof c)) { snprintf(g_ext.call_user, sizeof g_ext.call_user, "%s", c); save(); } else kui_toast("称呼最多 12 个字，不能有换行或花括号"); }
    if (s_pb) pc_draw();
}
static void call_edit(lv_event_t *e) { (void)e; kui_keyboard_open_ex("怎么称呼你", g_ext.call_user, KB_TEXT, 12, call_done, NULL); }
static void emoji_sw(lv_event_t *e) { g_ext.emoji = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED); save(); }
static void mood_sw(lv_event_t *e) { g_ext.mood = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED); save(); pc_draw(); }
static void bmood_sw(lv_event_t *e) { g_ext.bub_src_mood = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED); save(); kapi_r42_reapply(); }
static void open_pers(lv_event_t *e) { (void)e; nav_go(&PAGE_PERSONA, NULL, VIA_SUB); }
static void pc_draw(void)
{
    lv_obj_clean(s_pb);
    lv_obj_t *s1 = kui_sec(s_pb, "说话风格"); lv_obj_set_style_pad_left(s1, 20, 0);
    kui_seg(pad_box(s_pb), STYLES, NULL, 5, g_ext.speech_style, 36, style_cb);
    lv_obj_t *s2 = kui_sec(s_pb, "称呼与性格"); lv_obj_set_style_pad_left(s2, 20, 0); lv_obj_set_style_margin_top(s2, 6, 0);
    lv_obj_t *l = kui_list(pad_box(s_pb));
    kui_row(l, "badge", "怎么称呼你", g_ext.call_user[0] ? g_ext.call_user : "不称呼", true, call_edit, NULL);
    static const char *const PN[] = {"温柔", "活泼", "平静", "调皮"};
    kui_row(l, "mood", "性格与回复语言", PN[g_set.personality >= 0 && g_set.personality < 4 ? g_set.personality : 1], true, open_pers, NULL);
    lv_obj_t *r = kui_row(l, "sparkle", "回复里用表情符号", NULL, false, NULL, NULL); kui_switch(r, g_ext.emoji, emoji_sw, NULL);
    if (g_ext.persona[0]) { char pv[64]; snprintf(pv, sizeof pv, "%.40s", g_ext.persona); kui_row(l, "note", "自定义人设（在 App 编辑）", pv, false, NULL, NULL); }
    kui_list_done(l);
    lv_obj_t *s3 = kui_sec(s_pb, "情绪"); lv_obj_set_style_pad_left(s3, 20, 0); lv_obj_set_style_margin_top(s3, 6, 0);
    lv_obj_t *l2 = kui_list(pad_box(s_pb));
    r = kui_row(l2, "kobi", "Kobi 有情绪", "无聊、开心、犯困会写在脸上", false, NULL, NULL); kui_switch(r, g_ext.mood, mood_sw, NULL);
    if (g_ext.mood) { r = kui_row(l2, "chat", "情绪气泡", "久别问候、早安、无聊时", false, NULL, NULL); kui_switch(r, g_ext.bub_src_mood, bmood_sw, NULL); }
    kui_list_done(l2);
    if (g_ext.mood) kui_seg(pad_box(s_pb), MOODLV, NULL, 3, g_ext.mood_level, 34, moodlv_cb);
    lv_obj_t *gap = kui_obj(s_pb); lv_obj_set_size(gap, 10, 10);
}
static void pc_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "人设与称呼", NULL);
    s_pb = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(s_pb, 0, 0); lv_obj_set_style_pad_row(s_pb, 4, 0);
    pc_draw();
}
static void pc_destroy(void) { s_pb = NULL; }
const kui_page_def_t PAGE_PERSONA_CALL = {"personaCall", pc_create, pc_destroy, false};

/* ---------------- 息屏与夜间 ---------------- */
static lv_obj_t *s_wb;
static void pw_draw(void);
static const char *const DIMS[] = {"不暗屏", "1 分", "2 分", "5 分", "10 分"};
static const int DIMV[] = {0, 1, 2, 5, 10};
static const char *const WAKES[] = {"15 秒", "30 秒", "60 秒"};
static const int WAKEV[] = {15, 30, 60};
static void dim_cb(int i) { g_ext.dim_after_min = DIMV[i]; save(); }
static void wake_cb(int i) { g_ext.night_wake_s = WAKEV[i]; save(); }
static void night_sw(lv_event_t *e) { g_ext.night_mode = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED); save(); pw_draw(); }
static void nlvl(lv_event_t *e)
{
    int v = kui_slider_get(lv_event_get_target(e));        /* 0..100 → 1..10 % */
    int lv = 1 + v * 9 / 100; if (lv > 10) lv = 10;
    g_ext.night_level = lv;
    hal_backlight_set(lv);                                  /* 拖动时预览夜间亮度 */
    if (lv_event_get_code(e) == LV_EVENT_READY || lv_event_get_code(e) == LV_EVENT_RELEASED) { hal_backlight_set(g_set.brightness); save(); }
}
static int idx_of(const int *a, int n, int v) { for (int i = 0; i < n; i++) if (a[i] == v) return i; return 0; }
static void pw_draw(void)
{
    lv_obj_clean(s_wb);
    lv_obj_t *s1 = kui_sec(s_wb, "无人触碰时先暗屏"); lv_obj_set_style_pad_left(s1, 20, 0);
    kui_seg(pad_box(s_wb), DIMS, NULL, 5, idx_of(DIMV, 5, g_ext.dim_after_min), 36, dim_cb);
    char t[96]; snprintf(t, sizeof t, "暗屏后仍按「自动息屏」关闭屏幕；暗屏时第一下触摸只唤醒");
    lv_obj_t *h = kui_label(s_wb, t, &kobi_font_b11, T.on_surface_var); lv_obj_set_style_pad_hor(h, 20, 0); lv_obj_set_width(h, lv_pct(100)); lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    lv_obj_t *s2 = kui_sec(s_wb, "夜间模式"); lv_obj_set_style_pad_left(s2, 20, 0); lv_obj_set_style_margin_top(s2, 6, 0);
    lv_obj_t *l = kui_list(pad_box(s_wb));
    lv_obj_t *r = kui_row(l, "moon", "夜间模式", NULL, false, NULL, NULL); kui_switch(r, g_ext.night_mode, night_sw, NULL);
    kui_list_done(l);
    snprintf(t, sizeof t, "%s–%s 闲置 1 分钟后 Kobi 睡觉、屏幕极暗", g_ext.night_from, g_ext.night_to);
    lv_obj_t *h2 = kui_label(s_wb, t, &kobi_font_b11, T.on_surface_var); lv_obj_set_style_pad_hor(h2, 20, 0); lv_obj_set_width(h2, lv_pct(100)); lv_label_set_long_mode(h2, LV_LABEL_LONG_WRAP);
    if (g_ext.night_mode) {
        lv_obj_t *l1 = kui_label(s_wb, "夜间亮度", &kobi_font_b11, T.on_surface_var); lv_obj_set_style_pad_left(l1, 20, 0);
        lv_obj_t *sw = pad_box(s_wb);
        lv_obj_t *sl = kui_slider(sw, 292, (g_ext.night_level - 1) * 100 / 9, "bright", nlvl, NULL); lv_obj_set_height(sl, 34);
        lv_obj_t *l2 = kui_label(s_wb, "被摸醒后保持亮屏", &kobi_font_b11, T.on_surface_var); lv_obj_set_style_pad_left(l2, 20, 0);
        kui_seg(pad_box(s_wb), WAKES, NULL, 3, idx_of(WAKEV, 3, g_ext.night_wake_s), 34, wake_cb);
    }
    lv_obj_t *n = kui_label(s_wb, "夜间时段与作息设置相同（App 里修改）；闹钟和计时结束会点亮屏幕", &kobi_font_b11, T.on_surface_var);
    lv_obj_set_style_pad_hor(n, 20, 0); lv_obj_set_style_pad_top(n, 6, 0); lv_obj_set_width(n, lv_pct(100)); lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
    lv_obj_t *gap = kui_obj(s_wb); lv_obj_set_size(gap, 10, 10);
}
static void pw_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "息屏与夜间", NULL);
    s_wb = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(s_wb, 0, 0); lv_obj_set_style_pad_row(s_wb, 4, 0);
    pw_draw();
}
static void pw_destroy(void) { s_wb = NULL; }
const kui_page_def_t PAGE_POWER = {"power", pw_create, pw_destroy, false};
