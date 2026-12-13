/* 全屏键盘（原型 ui.js Keyboard）：顶栏（返回 / 输入框 / 显示密码 / 完成）+ 拼音候选条 + 四行键。
 * 中文拼音：kobi_core/pinyin.c（GB2312 全部 6763 字 + 1.4 万常用词，DP 组句与原型一致）。
 * 模式：文字（默认中文）/ 密码与 Key（英文、圆点、可显示）/ 网址（英文）。
 * 动画：从底部弹入（原型 Spring(240→0, SPR.def)），收起 k900 z1；按键圆角 8→14 弹簧形变 + 按键气泡；退格长按连删。 */
#include "kui.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define VMAX 512
static lv_obj_t *s_kb, *s_in, *s_val_l, *s_comp_l, *s_cur, *s_ph, *s_cand, *s_keys, *s_eye, *s_space_l;
static char s_val[VMAX], s_py[25];
static int s_max;
static kb_mode_t s_mode;
static bool s_zh, s_num, s_shift, s_caps, s_reveal, s_closing;
static uint32_t s_shift_t;
static kui_input_cb_t s_cb; static void *s_ud;
static py_cand_t s_cands[32]; static int s_ncand;
static lv_timer_t *s_rep, *s_blink;

bool kui_keyboard_is_open(void) { return s_kb != NULL && !s_closing; }
static bool is_pw(void) { return s_mode == KB_PASSWORD || s_mode == KB_KEY; }
static int u8count(const char *s) { int n = 0; for (; *s; s++) if ((*s & 0xC0) != 0x80) n++; return n; }

static void commit(const char *t)
{
    if (u8count(s_val) + u8count(t) > s_max) return;
    if (strlen(s_val) + strlen(t) + 1 > sizeof s_val) return;
    strcat(s_val, t);
}
static void render_keys(void);
static void cand_cb(lv_event_t *e);
static void render_input(void)
{
    if (is_pw() && !s_reveal) {
        char dots[VMAX * 3 + 1]; size_t n = 0; int c = u8count(s_val);
        for (int i = 0; i < c && n + 3 < sizeof dots; i++) { memcpy(dots + n, "•", 3); n += 3; }
        dots[n] = 0; lv_label_set_text(s_val_l, dots);
    } else kui_label_safe_text(s_val_l, s_val);
    char disp[64] = ""; if (s_py[0]) py_split_display(s_py, disp, sizeof disp);
    lv_label_set_text(s_comp_l, disp);
    bool empty = !s_val[0] && !s_py[0];
    if (empty) lv_obj_remove_flag(s_ph, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_ph, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(s_in);
    lv_obj_scroll_to_x(s_in, LV_COORD_MAX, LV_ANIM_OFF);
}
static void render_composition(void)
{
    /* 只有拼音变了才查词和重建候选；空格键只换文字，不替换对象。 */
    if (s_space_l) lv_label_set_text(s_space_l, s_zh && s_py[0] ? "选定" : "空格");
    lv_obj_clean(s_cand);
    s_ncand = 0;
    if (s_zh && s_py[0] && !is_pw()) {
        s_ncand = py_candidates(s_py, s_cands, 30);
        for (int i = 0; i < s_ncand; i++) {
            lv_obj_t *b = kui_obj(s_cand);
            lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_size(b, LV_SIZE_CONTENT, 26); lv_obj_set_style_pad_hor(b, 9, 0);
            lv_obj_set_style_radius(b, 8, 0);
            lv_obj_set_style_bg_color(b, T.sc_highest, LV_STATE_PRESSED); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
            lv_obj_t *l = kui_label(b, s_cands[i].text, i == 0 ? &kobi_font_b14 : &kobi_font_r13, i == 0 ? T.primary : T.on_surface);
            lv_obj_center(l);
            lv_obj_add_event_cb(b, cand_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        }
        lv_obj_scroll_to_x(s_cand, 0, LV_ANIM_OFF);
    }
}
static void cand_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_closing || i < 0 || i >= s_ncand) return;
    commit(s_cands[i].text);
    memmove(s_py, s_py + s_cands[i].consume, strlen(s_py + s_cands[i].consume) + 1);
    render_input();
    render_composition();
}

/* ---------- 关闭 ---------- */
static void stop_repeat(void)
{
    if (s_rep) { lv_timer_delete(s_rep); s_rep = NULL; }
}
static void kb_free(void)
{
    stop_repeat();
    if (s_blink) { lv_timer_delete(s_blink); s_blink = NULL; }
}
static void kb_deleted(lv_event_t *e)
{
    (void)e;
    kb_free();
    s_kb = s_in = s_val_l = s_comp_l = s_cur = s_ph = s_cand = s_keys = s_eye = s_space_l = NULL;
    s_closing = false;
}
static void y_exec(void *o, int32_t v) { lv_obj_set_y((lv_obj_t *)o, v); }
static void slide_out_done(lv_anim_t *a) { lv_obj_delete((lv_obj_t *)a->var); }
static void close_kb(bool ok, bool animate)
{
    if (!s_kb || s_closing) return;
    kui_input_cb_t cb = s_cb; void *ud = s_ud;
    s_cb = NULL;
    char out[VMAX]; snprintf(out, sizeof out, "%s", s_val);
    if (animate) {
        s_closing = true;
        kb_free();
        lv_obj_remove_flag(s_kb, LV_OBJ_FLAG_CLICKABLE);
        lv_anim_t a; lv_anim_init(&a);
        lv_anim_set_var(&a, s_kb); lv_anim_set_exec_cb(&a, y_exec);
        lv_anim_set_values(&a, lv_obj_get_y(s_kb), 240); lv_anim_set_duration(&a, 260);   /* 原型收起：k900 z1，约 260 ms 无回弹 */
        lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
        lv_anim_set_completed_cb(&a, slide_out_done);
        lv_anim_start(&a);
    } else lv_obj_delete(s_kb);
    if (cb) cb(ok ? out : NULL, ud);
}
void kui_keyboard_close(void) { if (s_kb) { s_cb = NULL; lv_anim_delete(s_kb, NULL); lv_obj_delete(s_kb); } }

static void done(void) { if (s_py[0]) { commit(s_py); s_py[0] = 0; } close_kb(true, true); }

/* ---------- 按键 ---------- */
enum { K_CHAR, K_SHIFT, K_BKSP, K_PAGE, K_LANG, K_SPACE, K_ENTER };
typedef struct { uint8_t kind; char ch[8]; } kbkey_t;
static kbkey_t s_kd[48]; static int s_nk;
static void backspace(void)
{
    /* 回调期间必须保留被按下的键，LVGL 才能继续把松开/取消发给它。 */
    if (s_py[0]) {
        s_py[strlen(s_py) - 1] = 0;
        render_composition();
    } else {
        size_t n = strlen(s_val);
        if (!n) return;
        do { n--; } while (n && (s_val[n] & 0xC0) == 0x80);
        s_val[n] = 0;
    }
    render_input();
}
static void press(kbkey_t *k)
{
    if (!k || s_closing) return;
    char old_py[sizeof s_py]; memcpy(old_py, s_py, sizeof old_py);
    bool old_shift = s_shift, old_caps = s_caps, old_num = s_num, old_zh = s_zh;
    switch (k->kind) {
    case K_BKSP: backspace(); return;
    case K_SHIFT: {
        uint32_t now = lv_tick_get();
        if (s_shift && now - s_shift_t < 350) { s_caps = true; s_shift = false; }
        else if (s_caps) s_caps = false;
        else s_shift = !s_shift;
        s_shift_t = now;
        break;
    }
    case K_PAGE: s_num = !s_num; break;
    case K_LANG: if (s_py[0]) { commit(s_py); s_py[0] = 0; } s_zh = !s_zh; break;
    case K_SPACE:
        if (s_py[0]) {
            py_cand_t c[2]; int n = py_candidates(s_py, c, 1);
            if (n) { commit(c[0].text); memmove(s_py, s_py + c[0].consume, strlen(s_py + c[0].consume) + 1); }
            else { commit(s_py); s_py[0] = 0; }
        } else commit(" ");
        break;
    case K_ENTER: if (s_py[0]) { commit(s_py); s_py[0] = 0; } else { done(); return; } break;
    default: {
        const char *c = k->ch;
        bool letter = c[0] >= 'a' && c[0] <= 'z' && !c[1];
        if (s_zh && letter && !s_num && !is_pw()) { size_t n = strlen(s_py); if (n < 24) { s_py[n] = c[0]; s_py[n + 1] = 0; } }
        else {
            if (s_py[0]) { commit(s_py); s_py[0] = 0; }
            char t[8]; snprintf(t, sizeof t, "%s", c);
            if (letter && (s_shift || s_caps) && !s_zh) t[0] -= 32;
            commit(t);
        }
        if (s_shift) s_shift = false;
    }
    }
    if (old_shift != s_shift || old_caps != s_caps || old_num != s_num || old_zh != s_zh)
        render_keys();
    if (strcmp(old_py, s_py) != 0) render_composition();
    render_input();
}
/* 按键气泡（原型 .key-pop，无阴影） */
static void key_pop(lv_obj_t *b, const char *txt)
{
    lv_area_t a; lv_obj_get_coords(b, &a);
    lv_obj_t *p = kui_obj(s_kb);
    lv_obj_add_flag(p, LV_OBJ_FLAG_IGNORE_LAYOUT | LV_OBJ_FLAG_FLOATING);
    lv_obj_set_size(p, 30, 38);
    lv_obj_set_pos(p, (a.x1 + a.x2) / 2 - 15, LV_MAX(0, a.y1 - lv_obj_get_y(s_kb) - 36));
    lv_obj_set_style_radius(p, 10, 0);
    lv_obj_set_style_bg_color(p, T.sc_lowest, 0); lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(p, 1, 0); lv_obj_set_style_border_color(p, T.outline_var, 0);   /* 用细描边区分层级，代替原型的投影 */
    lv_obj_t *l = kui_label(p, txt, &kobi_font_r20, T.on_surface); lv_obj_center(l);
    /* 对象删除时 LVGL 自动撤销其动画，避免快速关闭再打开时命中旧指针。 */
    lv_obj_delete_delayed(p, 160);
}
static void rep_tick(lv_timer_t *t)
{
    if (!s_kb || s_closing) { stop_repeat(); return; }
    lv_timer_set_period(t, 70);
    backspace();
    if (!s_py[0] && !s_val[0]) stop_repeat();
}
static void key_ev(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    kbkey_t *k = &s_kd[(int)(intptr_t)lv_event_get_user_data(e)];
    lv_obj_t *b = lv_event_get_current_target(e);
    if (s_closing) return;
    if (c == LV_EVENT_PRESSED) {
        if (k->kind == K_CHAR && (!is_pw() || s_reveal)) {
            char t[8]; snprintf(t, sizeof t, "%s", k->ch);
            if (t[0] >= 'a' && t[0] <= 'z' && !t[1] && (s_shift || s_caps) && !s_zh) t[0] -= 32;
            key_pop(b, t);
        }
        if (k->kind == K_BKSP) {
            stop_repeat();
            backspace();
            if (s_py[0] || s_val[0]) s_rep = lv_timer_create(rep_tick, 420, NULL);
        }
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST || c == LV_EVENT_INDEV_RESET) {
        if (k->kind == K_BKSP) stop_repeat();
        if (c == LV_EVENT_RELEASED && k->kind != K_BKSP) press(k);
    }
}
static lv_obj_t *krow(void)
{
    lv_obj_t *r = kui_obj(s_keys);
    lv_obj_set_width(r, lv_pct(100)); lv_obj_set_flex_grow(r, 1);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(r, 3, 0);
    return r;
}
static void spacer(lv_obj_t *r, int grow) { lv_obj_t *s = kui_obj(r); lv_obj_set_height(s, lv_pct(100)); lv_obj_set_flex_grow(s, (uint8_t)grow); }
static void key(lv_obj_t *row, int kind, const char *ch, const char *label, const char *icon, int grow, int style /*0 普通 1 功能 2 强调 3 选中*/)
{
    if (s_nk >= 48) return;
    int idx = s_nk++;
    s_kd[idx].kind = (uint8_t)kind; snprintf(s_kd[idx].ch, sizeof s_kd[idx].ch, "%s", ch ? ch : "");
    lv_obj_t *b = kui_obj(row);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_height(b, lv_pct(100)); lv_obj_set_flex_grow(b, (uint8_t)grow);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_radius(b, 14, LV_STATE_PRESSED);
    lv_color_t bg = style == 2 ? T.primary : style == 3 ? T.primary_c : style == 1 ? T.sc_high : T.sc_lowest;
    lv_color_t fg = style == 2 ? T.on_primary : style == 3 ? T.on_primary_c : T.on_surface;
    lv_obj_set_style_bg_color(b, bg, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, style == 2 ? lv_color_mix(T.on_primary, T.primary, 31) : T.sc_highest, LV_STATE_PRESSED);
    lv_obj_set_style_transition(b, kui_tr_fast(), 0);
    lv_obj_set_style_transition(b, kui_tr_fast(), LV_STATE_PRESSED);
    if (icon) { lv_obj_t *ic = kui_icon(b, icon, 18, fg); lv_obj_center(ic); }
    else { lv_obj_t *l = kui_label(b, label, style == 1 ? &kobi_font_b12 : &kobi_font_r13, fg); lv_obj_center(l); }
    if (kind == K_SPACE) s_space_l = lv_obj_get_child(b, 0);
    lv_obj_add_event_cb(b, key_ev, LV_EVENT_PRESSED, (void *)(intptr_t)idx);
    lv_obj_add_event_cb(b, key_ev, LV_EVENT_RELEASED, (void *)(intptr_t)idx);
    lv_obj_add_event_cb(b, key_ev, LV_EVENT_PRESS_LOST, (void *)(intptr_t)idx);
    if (kind == K_BKSP) lv_obj_add_event_cb(b, key_ev, LV_EVENT_INDEV_RESET, (void *)(intptr_t)idx);
}
static const char *L1 = "qwertyuiop", *L2 = "asdfghjkl", *L3 = "zxcvbnm", *N1 = "1234567890";
static const char *const N2_ZH[] = {"-", "/", "：", "；", "（", "）", "¥", "@", "“", "”"}, *const N2_EN[] = {"-", "/", ":", ";", "(", ")", "$", "@", "\"", "'"};
static const char *const N3_ZH[] = {"。", "，", "？", "！", "、"}, *const N3_EN[] = {".", ",", "?", "!", "'"};
static void render_keys(void)
{
    stop_repeat();
    lv_obj_clean(s_keys); s_space_l = NULL; s_nk = 0;
    bool up = s_shift || s_caps;
    char c[2] = {0, 0}, lab[2] = {0, 0};
    if (!s_num) {
        lv_obj_t *r = krow();
        for (const char *p = L1; *p; p++) { c[0] = *p; lab[0] = up && !s_zh ? *p - 32 : *p; key(r, K_CHAR, c, lab, NULL, 10, 0); }
        r = krow(); spacer(r, 5);
        for (const char *p = L2; *p; p++) { c[0] = *p; lab[0] = up && !s_zh ? *p - 32 : *p; key(r, K_CHAR, c, lab, NULL, 10, 0); }
        spacer(r, 5);
        r = krow();
        key(r, K_SHIFT, NULL, NULL, s_caps || s_shift ? "shiftf" : "shift", 15, s_caps || s_shift ? 3 : 1);
        for (const char *p = L3; *p; p++) { c[0] = *p; lab[0] = up && !s_zh ? *p - 32 : *p; key(r, K_CHAR, c, lab, NULL, 10, 0); }
        key(r, K_BKSP, NULL, NULL, "bksp", 15, 1);
    } else {
        lv_obj_t *r = krow();
        for (const char *p = N1; *p; p++) { c[0] = *p; key(r, K_CHAR, c, c, NULL, 10, 0); }
        r = krow();
        for (int i = 0; i < 10; i++) { const char *t = s_zh ? N2_ZH[i] : N2_EN[i]; key(r, K_CHAR, t, t, NULL, 10, 0); }
        r = krow();
        key(r, K_CHAR, "#", "#+=", NULL, 15, 1);
        for (int i = 0; i < 5; i++) { const char *t = s_zh ? N3_ZH[i] : N3_EN[i]; key(r, K_CHAR, t, t, NULL, 10, 0); }
        key(r, K_BKSP, NULL, NULL, "bksp", 15, 1);
    }
    lv_obj_t *r = krow();
    key(r, K_PAGE, NULL, s_num ? "ABC" : "?123", NULL, 14, 1);
    if (!is_pw() && s_mode != KB_URL) key(r, K_LANG, NULL, s_zh ? "中" : "英", NULL, 10, 1);
    key(r, K_SPACE, NULL, s_zh && s_py[0] ? "选定" : "空格", NULL, 40, 0);
    key(r, K_CHAR, s_zh ? "。" : ".", s_zh ? "。" : ".", NULL, 10, 1);
    key(r, K_ENTER, NULL, NULL, "check", 14, 2);
}

static void cancel_cb(lv_event_t *e) { (void)e; close_kb(false, true); }
static void done_cb(lv_event_t *e) { (void)e; done(); }
static void eye_cb(lv_event_t *e) { (void)e; if (s_closing) return; s_reveal = !s_reveal; kui_icon_set(lv_obj_get_child(s_eye, 0), s_reveal ? "eyeoff" : "eye", 18); render_input(); }
static void blink_tick(lv_timer_t *t) { (void)t; if (s_cur) { if (lv_obj_has_flag(s_cur, LV_OBJ_FLAG_HIDDEN)) lv_obj_remove_flag(s_cur, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_cur, LV_OBJ_FLAG_HIDDEN); } }
static void in_exec(void *o, int32_t v) { lv_obj_set_y((lv_obj_t *)o, 240 - (int32_t)((int64_t)240 * v >> 10)); }

void kui_keyboard_open_ex(const char *title, const char *init, kb_mode_t mode, int max, kui_input_cb_t cb, void *ud)
{
    if (s_kb) kui_keyboard_close();
    s_cb = cb; s_ud = ud; s_mode = mode; s_max = max > 0 ? max : 200;
    s_zh = mode == KB_TEXT; s_num = false; s_shift = s_caps = s_reveal = s_closing = false; s_py[0] = 0;
    snprintf(s_val, sizeof s_val, "%s", init ? init : "");
    s_kb = kui_obj(nav_overlay());
    lv_obj_add_flag(s_kb, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_kb, KUI_FLAG_MODAL);
    lv_obj_add_event_cb(s_kb, kb_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_set_size(s_kb, KUI_W, KUI_H);
    lv_obj_set_style_bg_color(s_kb, T.sc, 0); lv_obj_set_style_bg_opa(s_kb, LV_OPA_COVER, 0);
    /* 顶栏 */
    lv_obj_t *top = kui_obj(s_kb);
    lv_obj_set_size(top, KUI_W, 38);
    lv_obj_set_style_bg_color(top, T.bg, 0); lv_obj_set_style_bg_opa(top, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(top, 4, 0); lv_obj_set_style_pad_column(top, 4, 0);
    lv_obj_t *bk = kui_ibtn(top, "back", 20, IB_PLAIN, cancel_cb, NULL); lv_obj_set_size(bk, 32, 32);
    s_in = kui_obj(top);
    lv_obj_set_height(s_in, 30); lv_obj_set_flex_grow(s_in, 1);
    lv_obj_set_style_radius(s_in, 10, 0); lv_obj_set_style_bg_color(s_in, T.sc_high, 0); lv_obj_set_style_bg_opa(s_in, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(s_in, 9, 0);
    lv_obj_set_flex_flow(s_in, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(s_in, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_flag(s_in, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(s_in, LV_DIR_HOR); lv_obj_set_scrollbar_mode(s_in, LV_SCROLLBAR_MODE_OFF);
    s_ph = kui_label(s_in, title ? title : "", &kobi_font_r13, T.on_surface_var); lv_obj_set_style_text_opa(s_ph, 178, 0);
    s_val_l = kui_label(s_in, "", &kobi_font_r13, T.on_surface);
    s_comp_l = kui_label(s_in, "", &kobi_font_r13, T.primary);
    lv_obj_set_style_text_decor(s_comp_l, LV_TEXT_DECOR_UNDERLINE, 0);
    s_cur = kui_obj(s_in); lv_obj_set_size(s_cur, 2, 15); lv_obj_set_style_bg_color(s_cur, T.primary, 0); lv_obj_set_style_bg_opa(s_cur, LV_OPA_COVER, 0);
    lv_obj_set_style_margin_left(s_cur, 1, 0);
    if (is_pw()) { s_eye = kui_ibtn(top, "eye", 18, IB_PLAIN, eye_cb, NULL); lv_obj_set_size(s_eye, 32, 32); }
    lv_obj_t *ok = kui_ibtn(top, "check", 18, IB_FILLED, done_cb, NULL); lv_obj_set_size(ok, 32, 32);
    /* 候选条 */
    s_cand = kui_obj(s_kb);
    lv_obj_set_pos(s_cand, 0, 38); lv_obj_set_size(s_cand, KUI_W, is_pw() ? 0 : 30);
    lv_obj_set_flex_flow(s_cand, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(s_cand, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(s_cand, 4, 0); lv_obj_set_style_pad_column(s_cand, 2, 0);
    lv_obj_add_flag(s_cand, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(s_cand, LV_DIR_HOR); lv_obj_set_scrollbar_mode(s_cand, LV_SCROLLBAR_MODE_OFF);
    if (is_pw()) lv_obj_add_flag(s_cand, LV_OBJ_FLAG_HIDDEN);
    /* 键区 */
    s_keys = kui_obj(s_kb);
    int ky = is_pw() ? 38 : 68;
    lv_obj_set_pos(s_keys, 0, ky); lv_obj_set_size(s_keys, KUI_W, KUI_H - ky);
    lv_obj_set_style_pad_left(s_keys, 3, 0); lv_obj_set_style_pad_right(s_keys, 3, 0);
    lv_obj_set_style_pad_top(s_keys, 2, 0); lv_obj_set_style_pad_bottom(s_keys, 4, 0);
    lv_obj_set_flex_flow(s_keys, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_keys, 4, 0);
    render_keys();
    render_composition();
    render_input();
    s_blink = lv_timer_create(blink_tick, 500, NULL);
    /* 从底部弹入：原型 Spring(240→0, SPR.def) */
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, s_kb); lv_anim_set_exec_cb(&a, in_exec);
    lv_anim_set_values(&a, 0, 1024); lv_anim_set_duration(&a, kui_spring_dur(1)); lv_anim_set_path_cb(&a, kui_spring_path_def);
    in_exec(s_kb, 0);
    lv_anim_start(&a);
}
void kui_keyboard_open(const char *title, const char *init, bool password, kui_input_cb_t cb, void *ud)
{
    kui_keyboard_open_ex(title, init, password ? KB_PASSWORD : KB_TEXT, 200, cb, ud);
}
/* 文本设置：字库里没有的字替换为 □（生僻字占位，而不是空白） */
static bool glyph_ok(uint32_t cp, void *ud)
{
    const lv_font_t *f = (const lv_font_t *)ud;
    lv_font_glyph_dsc_t g;
    if (cp == '\n' || cp == '\t') return true;
    return lv_font_get_glyph_dsc(f, &g, cp, 0) && !g.is_placeholder;
}
bool kui_label_safe_text(lv_obj_t *label, const char *txt)
{
    const lv_font_t *f = lv_obj_get_style_text_font(label, 0);
    char *t = text_placeholder(txt ? txt : "", glyph_ok, (void *)f);
    if (!t) { lv_label_set_text(label, txt ? txt : ""); return false; }
    bool changed = strcmp(t, txt ? txt : "") != 0;
    lv_label_set_text(label, t);
    free(t);
    return changed;
}
/* 测试钩子（模拟器脚本 kbtype）：按字母键输入拼音，'_' 代表空格（选定首个候选），'#' 代表完成 */
void kui_kb_test_type(const char *s)
{
    for (; s && *s && s_kb; s++) {
        kbkey_t k; memset(&k, 0, sizeof k);
        if (*s == '_') k.kind = K_SPACE;
        else if (*s == '#') k.kind = K_ENTER;
        else if (*s == '<') k.kind = K_BKSP;
        else if (*s == '^') k.kind = K_LANG;
        else { k.kind = K_CHAR; k.ch[0] = *s; }
        press(&k);
    }
}
#ifdef KOBI_SIM
/* Host LVGL regression probe. Always redact passwords/API keys, even with reveal on. */
void kui_kb_sim_state(void)
{
    if (!s_kb || s_closing) { puts("KB closed"); return; }
    const char *val = is_pw() ? (s_reveal ? "<revealed>" : lv_label_get_text(s_val_l)) : s_val;
    printf("KB val=<%s> py=<%s> candidates=%d repeat=%d\n", val, s_py, s_ncand, s_rep != NULL);
}
#endif
