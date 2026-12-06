/* 全屏键盘：QWERTY、大小写（双击锁定）、数字和符号、密码模式（圆点 + 可切换显示）。
 * 第 1 轮未移植拼音输入法（原型的小词表 DP 组句），中文请用语音。 */
#include "kui.h"
#include <string.h>
#include <stdio.h>

static lv_obj_t *s_kb, *s_field, *s_keys, *s_eye;
static char s_buf[256];
static bool s_pw, s_show, s_shift, s_lock, s_sym;
static uint32_t s_shift_t;
static kui_input_cb_t s_cb; static void *s_ud;

bool kui_keyboard_is_open(void) { return s_kb != NULL; }

static void update_field(void)
{
    if (!s_field) return;
    if (s_pw && !s_show) {
        char dots[256 * 3 + 1]; size_t n = 0;
        for (const char *p = s_buf; *p; p++) if ((*p & 0xC0) != 0x80) { memcpy(dots + n, "•", 3); n += 3; }
        dots[n] = 0;
        lv_label_set_text(s_field, n ? dots : "");
    } else lv_label_set_text(s_field, s_buf);
}
static void close_kb(bool ok)
{
    if (!s_kb) return;
    kui_input_cb_t cb = s_cb; void *ud = s_ud;
    char out[256]; snprintf(out, sizeof out, "%s", s_buf);
    lv_obj_delete(s_kb);
    s_kb = s_field = s_keys = s_eye = NULL;
    if (cb) cb(ok ? out : NULL, ud);
}
static void build_keys(void);
static void key_cb(lv_event_t *e)
{
    const char *k = (const char *)lv_event_get_user_data(e);
    size_t n = strlen(s_buf);
    if (!strcmp(k, "⌫")) {
        if (n) { do { n--; } while (n && (s_buf[n] & 0xC0) == 0x80); s_buf[n] = 0; }
    } else if (!strcmp(k, "⇧")) {
        uint32_t now = lv_tick_get();
        if (s_shift && now - s_shift_t < 350) s_lock = true;
        else { s_shift = !s_shift; s_lock = false; }
        s_shift_t = now;
        build_keys(); return;
    } else if (!strcmp(k, "123") || !strcmp(k, "ABC")) { s_sym = !s_sym; build_keys(); return; }
    else if (!strcmp(k, "确定")) { close_kb(true); return; }
    else if (!strcmp(k, "空格")) { if (n + 1 < sizeof s_buf) strcat(s_buf, " "); }
    else {
        char c[8]; snprintf(c, sizeof c, "%s", k);
        if (s_shift && !s_sym && c[0] >= 'a' && c[0] <= 'z' && !c[1]) c[0] -= 32;
        if (n + strlen(c) < sizeof s_buf) strcat(s_buf, c);
        if (s_shift && !s_lock) { s_shift = false; build_keys(); }
    }
    update_field();
}
static void key(lv_obj_t *row, const char *label, int w, bool special)
{
    lv_obj_t *b = kui_obj(row);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(b, w, 38);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_radius(b, 14, LV_STATE_PRESSED);
    bool on = !strcmp(label, "⇧") && s_shift;
    bool ok = !strcmp(label, "确定");
    lv_color_t bg = ok ? T.primary : on ? T.primary_c : special ? T.sc_highest : T.sc_lowest;
    lv_color_t fg = ok ? T.on_primary : on ? T.on_primary_c : T.on_surface;
    lv_obj_set_style_bg_color(b, bg, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, T.primary_c, LV_STATE_PRESSED);
    char disp[16]; snprintf(disp, sizeof disp, "%s", label);
    if (s_shift && !s_sym && disp[0] >= 'a' && disp[0] <= 'z' && !disp[1]) disp[0] -= 32;
    if (!strcmp(label, "⌫")) { lv_obj_t *ic = kui_icon(b, "bksp", 20, fg); lv_obj_center(ic); }
    else if (!strcmp(label, "⇧")) { lv_obj_t *ic = kui_icon(b, s_lock ? "shiftf" : "shift", 20, fg); lv_obj_center(ic); }
    else { lv_obj_t *l = kui_label(b, disp, (special || ok) ? &kobi_font_b12 : &kobi_font_r13, fg); lv_obj_center(l); }
    lv_obj_add_event_cb(b, key_cb, LV_EVENT_CLICKED, (void *)label);
}
static lv_obj_t *krow(void)
{
    lv_obj_t *r = kui_obj(s_keys);
    lv_obj_set_size(r, 316, 38);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, 2, 0);
    return r;
}
static const char *const R1[] = {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p"};
static const char *const R2[] = {"a", "s", "d", "f", "g", "h", "j", "k", "l"};
static const char *const R3[] = {"z", "x", "c", "v", "b", "n", "m"};
static const char *const S1[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"};
static const char *const S2[] = {"-", "/", ":", ";", "(", ")", "@", "&", "\""};
static const char *const S3[] = {".", ",", "?", "!", "'", "_", "#"};
static void build_keys(void)
{
    lv_obj_clean(s_keys);
    const char *const *a = s_sym ? S1 : R1, *const *b = s_sym ? S2 : R2, *const *c = s_sym ? S3 : R3;
    lv_obj_t *r = krow(); for (int i = 0; i < 10; i++) key(r, a[i], 29, false);
    r = krow(); for (int i = 0; i < 9; i++) key(r, b[i], 29, false);
    r = krow(); key(r, "⇧", 40, true); for (int i = 0; i < 7; i++) key(r, c[i], 29, false); key(r, "⌫", 40, true);
    r = krow(); key(r, s_sym ? "ABC" : "123", 52, true); key(r, "空格", 170, true); key(r, "确定", 80, false);
}
static void cancel_cb(lv_event_t *e) { (void)e; close_kb(false); }
static void eye_cb(lv_event_t *e) { (void)e; s_show = !s_show; kui_icon_set(lv_obj_get_child(s_eye, 0), s_show ? "eyeoff" : "eye", 20); update_field(); }
static void slide_cb(void *o, int32_t v) { lv_obj_set_y((lv_obj_t *)o, v); }

void kui_keyboard_open(const char *title, const char *init, bool password, kui_input_cb_t cb, void *ud)
{
    if (s_kb) close_kb(false);
    s_cb = cb; s_ud = ud; s_pw = password; s_show = false; s_shift = false; s_lock = false; s_sym = false;
    snprintf(s_buf, sizeof s_buf, "%s", init ? init : "");
    s_kb = kui_obj(nav_overlay());
    lv_obj_add_flag(s_kb, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s_kb, KUI_W, KUI_H);
    lv_obj_set_style_bg_color(s_kb, T.sc, 0); lv_obj_set_style_bg_opa(s_kb, LV_OPA_COVER, 0);
    lv_obj_t *top = kui_obj(s_kb);
    lv_obj_set_size(top, KUI_W, 40);
    lv_obj_t *cx = kui_ibtn(top, "close", 22, IB_PLAIN, cancel_cb, NULL); lv_obj_set_pos(cx, 4, 2);
    lv_obj_t *t = kui_label(top, title ? title : "", F_TITLE_M, T.on_surface); lv_obj_set_pos(t, 44, 11);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT); lv_obj_set_width(t, 220);
    if (password) { s_eye = kui_ibtn(top, "eye", 20, IB_PLAIN, eye_cb, NULL); lv_obj_set_pos(s_eye, 280, 2); }
    lv_obj_t *box = kui_obj(s_kb);
    lv_obj_set_pos(box, 8, 40); lv_obj_set_size(box, 304, 30);
    lv_obj_set_style_radius(box, 10, 0); lv_obj_set_style_bg_color(box, T.sc_lowest, 0); lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(box, 2, 0); lv_obj_set_style_border_color(box, T.primary, 0);
    s_field = kui_label(box, "", F_BODY_L, T.on_surface);
    lv_obj_set_width(s_field, 288); lv_label_set_long_mode(s_field, LV_LABEL_LONG_SCROLL);
    lv_obj_align(s_field, LV_ALIGN_LEFT_MID, 8, 0);
    s_keys = kui_obj(s_kb);
    lv_obj_set_pos(s_keys, 2, 74); lv_obj_set_size(s_keys, 316, 164);
    lv_obj_set_flex_flow(s_keys, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_keys, 3, 0);
    build_keys();
    update_field();
    /* 从底部进入 */
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, s_kb); lv_anim_set_exec_cb(&a, slide_cb);
    lv_anim_set_values(&a, 240, 0); lv_anim_set_duration(&a, 260); lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}
