/* r4.2 桌面消息气泡（DESIGN-r4.2 §3）：Kobi 右上方的大圆角气泡，无阴影 / 描边 / 发光。
 * 调度（来源、频率、静默、存续）全在 kbub；这里只负责画、动效与手势。
 * 手势：气泡本身不可点击（LVGL 命中落到桌面根），由桌面 touch_ev 先问 bubble_hit()：
 *   按在气泡里 → 归气泡（轻点 = 展开全文 / 跳转；横向拖 ≥ 16 px 跟手，松手 > 60 px 或速度够快就关闭，否则弹回；竖向不处理）；
 *   按在别处 → 一切照旧；开始拖 Kobi / 跟手转场 / 打开通知时气泡立即淡出。
 * 位置避开 Kobi 身体（中心 160,118 半径 68）与顶边 24 px 下拉区。动效按时间插值（kui_spring_path_def），与原型 SPR.def 同曲线。 */
#include "kui.h"
#include "kbub.h"
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>

#define BY 26
#define B_RIGHT 6
#define B_LEFT 10
#define BW_MIN 40
#define BW_FOLDED 126
#define BW_OPEN 172
#define B_PAD_X 10
#define B_PAD_Y 7
#define BH_MIN 30
static lv_obj_t *s_root, *s_box, *s_lbl, *s_t1, *s_t2;
static char s_id[12], s_page[16];
static bool s_expanded, s_trunc, s_on_kobi_layer;
static char s_full[KB_TEXT_MAX * 4 + 4];
static struct { bool on; lv_point_t p0, last; uint32_t t0, tl; float vx; bool moved; } G;

static void del_all(void) { if (s_box) { lv_obj_delete(s_box); s_box = NULL; } if (s_t1) { lv_obj_delete(s_t1); s_t1 = NULL; } if (s_t2) { lv_obj_delete(s_t2); s_t2 = NULL; } s_lbl = NULL; s_id[0] = 0; G.on = false; s_on_kobi_layer = false; }
static void dot(lv_obj_t **o, int d, int x, int y)
{
    *o = kui_obj(s_root); lv_obj_set_size(*o, d, d); lv_obj_set_pos(*o, x, y);
    lv_obj_set_style_radius(*o, d / 2, 0); lv_obj_set_style_bg_color(*o, T.sc_high, 0); lv_obj_set_style_bg_opa(*o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(*o, LV_OBJ_FLAG_CLICKABLE);
}
static void opa_cb(void *o, int32_t v) { lv_obj_set_style_opa((lv_obj_t *)o, (lv_opa_t)LV_CLAMP(0, v, 255), 0); }
static void ty_cb(void *o, int32_t v) { lv_obj_set_style_translate_y((lv_obj_t *)o, v, 0); }
static void tx_cb(void *o, int32_t v) { lv_obj_set_style_translate_x((lv_obj_t *)o, v, 0); }
static void anim(lv_obj_t *o, lv_anim_exec_xcb_t cb, int32_t a, int32_t b, uint32_t ms, bool spring, lv_anim_completed_cb_t done)
{
    lv_anim_t an; lv_anim_init(&an); lv_anim_set_var(&an, o); lv_anim_set_exec_cb(&an, cb); lv_anim_set_values(&an, a, b);
    lv_anim_set_duration(&an, ms); lv_anim_set_path_cb(&an, spring ? kui_spring_path_def : lv_anim_path_ease_out);
    if (done) lv_anim_set_completed_cb(&an, done);
    lv_anim_start(&an);
}
static void gone(lv_anim_t *a) { (void)a; del_all(); }
static void fade_out(int dir)
{
    if (!s_box) return;
    lv_anim_delete(s_box, NULL);
    anim(s_box, opa_cb, lv_obj_get_style_opa(s_box, 0), 0, 160, false, gone);
    if (dir) anim(s_box, tx_cb, lv_obj_get_style_translate_x(s_box, 0), dir * 140, 160, false, NULL);
    if (s_t1) { lv_obj_delete(s_t1); s_t1 = NULL; } if (s_t2) { lv_obj_delete(s_t2); s_t2 = NULL; }
}
static void layout(void)
{
    lv_obj_update_layout(s_root);
    const lv_font_t *font = lv_obj_get_style_text_font(s_lbl, 0);
    int spacing = lv_obj_get_style_text_letter_space(s_lbl, 0);
    int line_space = lv_obj_get_style_text_line_space(s_lbl, 0);
    int line_height = lv_font_get_line_height(font);
    int stride = line_height + line_space;
    int right = lv_obj_get_content_width(s_root) - B_RIGHT;
    int maxw = LV_MAX(BW_MIN, LV_MIN(right - B_LEFT, s_expanded ? BW_OPEN : BW_FOLDED));

    /* Measure the unwrapped text first; only switch to a fixed wrap width when necessary. */
    lv_point_t natural, wrapped;
    lv_text_get_size(&natural, s_full, font, spacing, line_space, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
    int w = LV_CLAMP(BW_MIN, natural.x + 2 * B_PAD_X, maxw);
    int textw = w - 2 * B_PAD_X;
    lv_text_get_size(&wrapped, s_full, font, spacing, line_space, textw, LV_TEXT_FLAG_NONE);
    int available = lv_obj_get_content_height(s_root) - BY - 20 - 2 * B_PAD_Y;
    int maxlines = s_expanded ? LV_MAX(1, (available + line_space) / stride) : 2;
    int lines = LV_MAX(1, (wrapped.y + line_space + stride - 1) / stride);
    int show = LV_MIN(lines, maxlines);
    int label_h = show * stride - line_space;
    int h = LV_MAX(BH_MIN, label_h + 2 * B_PAD_Y);
    int x = right - w;
    s_trunc = lines > show;

    lv_obj_set_pos(s_box, x, BY);
    lv_obj_set_size(s_box, w, h);
    lv_obj_set_style_radius(s_box, show == 1 ? h / 2 : 16, 0);
    lv_label_set_long_mode(s_lbl, s_trunc ? LV_LABEL_LONG_DOT : LV_LABEL_LONG_WRAP);
    lv_obj_set_size(s_lbl, textw, label_h);
    lv_label_set_text(s_lbl, s_full);
    lv_obj_center(s_lbl);
    if (s_t1) lv_obj_set_pos(s_t1, x + 2, BY + h + 1);
    if (s_t2) lv_obj_set_pos(s_t2, x - 4, BY + h + 9);
}
#ifdef KOBI_SIM
bool bubble_ui_layout_state(int *w, int *h, int *x, int *y, bool *more)
{
    if (!s_box) return false;
    lv_obj_update_layout(s_box);
    *w = lv_obj_get_width(s_box); *h = lv_obj_get_height(s_box);
    *x = lv_obj_get_x(s_box); *y = lv_obj_get_y(s_box); *more = s_trunc;
    return true;
}
#endif
void bubble_ui_show(const kb_item_t *it)
{
    if (!s_root) return;
    del_all();
    snprintf(s_id, sizeof s_id, "%s", it->id); snprintf(s_page, sizeof s_page, "%s", it->page); snprintf(s_full, sizeof s_full, "%s", it->text);
    s_expanded = false;
    dot(&s_t2, 5, 0, 0); dot(&s_t1, 8, 0, 0);   /* 尾巴：两个实心小圆指向 Kobi（不是阴影） */
    s_box = kui_obj(s_root);
    lv_obj_set_style_bg_color(s_box, T.sc_high, 0); lv_obj_set_style_bg_opa(s_box, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(s_box, B_PAD_X, 0); lv_obj_set_style_pad_ver(s_box, B_PAD_Y, 0);
    lv_obj_remove_flag(s_box, LV_OBJ_FLAG_CLICKABLE); lv_obj_remove_flag(s_box, LV_OBJ_FLAG_SCROLLABLE);
    s_lbl = kui_label(s_box, it->text, F_BODY_M, T.on_surface); lv_obj_set_style_text_line_space(s_lbl, 2, 0);
    layout();
    lv_obj_set_style_opa(s_box, 0, 0);
    anim(s_box, opa_cb, 0, 255, kui_spring_dur(1), false, NULL);
    anim(s_box, ty_cb, 8, 0, kui_spring_dur(1), true, NULL);
}
void bubble_ui_hide(const char *id, int how)
{
    if (!s_box || !id || strcmp(id, s_id)) return;
    fade_out(how == KB_DISMISSED && G.moved ? (lv_obj_get_style_translate_x(s_box, 0) >= 0 ? 1 : -1) : 0);
}
/* 桌面页挂载 / 卸载 */
void bubble_ui_attach(lv_obj_t *root)
{
    s_root = root; s_box = s_lbl = s_t1 = s_t2 = NULL; s_id[0] = 0; G.on = false;
    const kb_item_t *c = kbub_current(); if (c) bubble_ui_show(c);
}
void bubble_ui_detach(void) { if (s_on_kobi_layer) del_all(); s_root = NULL; s_box = s_lbl = s_t1 = s_t2 = NULL; s_id[0] = 0; G.on = false; }
bool bubble_ui_visible(void) { return s_box != NULL; }
/* 开始拖 Kobi / 转场 / 下拉通知：收起（记为已展示，how=nav） */
void bubble_ui_nav(void) { if (s_box && s_id[0]) { char id[12]; snprintf(id, sizeof id, "%s", s_id); kbub_dismiss(id, KB_DISMISSED, "nav"); } }

/* ---------- 手势（桌面 touch_ev 调用） ---------- */
bool bubble_hit(lv_point_t p)
{
    if (!s_box) return false;
    lv_area_t a; lv_obj_get_coords(s_box, &a);
    return p.x >= a.x1 - 4 && p.x <= a.x2 + 4 && p.y >= a.y1 - 4 && p.y <= a.y2 + 4;
}
void bubble_press(lv_point_t p) { memset(&G, 0, sizeof G); G.on = true; G.p0 = G.last = p; G.t0 = G.tl = lv_tick_get(); lv_anim_delete(s_box, tx_cb); }
void bubble_drag(lv_point_t p)
{
    if (!G.on || !s_box) return;
    uint32_t now = lv_tick_get(); float dt = (now - G.tl) / 1000.f;
    if (dt > .004f) { G.vx = G.vx * .5f + .5f * (p.x - G.last.x) / dt / 1000.f; G.tl = now; G.last = p; }
    int dx = p.x - G.p0.x, dy = p.y - G.p0.y;
    if (!G.moved && abs(dx) >= 16 && abs(dx) > abs(dy)) G.moved = true;
    if (G.moved) { lv_obj_set_style_translate_x(s_box, dx, 0); lv_obj_set_style_opa(s_box, (lv_opa_t)LV_CLAMP(60, 255 - abs(dx) * 2, 255), 0); }   /* 1:1 跟手 */
}
void bubble_release(lv_point_t p)
{
    if (!G.on || !s_box) { G.on = false; return; }
    G.on = false;
    int dx = p.x - G.p0.x, dy = p.y - G.p0.y;
    if (G.moved) {
        if (abs(dx) > 60 || fabsf(G.vx) > .45f) { char id[12]; snprintf(id, sizeof id, "%s", s_id); G.moved = true; kbub_dismiss(id, KB_DISMISSED, "swipe"); }
        else { anim(s_box, tx_cb, dx, 0, kui_spring_dur(1), true, NULL); anim(s_box, opa_cb, lv_obj_get_style_opa(s_box, 0), 255, 200, false, NULL); G.moved = false; }
        return;
    }
    if (abs(dx) > 10 || abs(dy) > 10 || lv_tick_get() - G.t0 > 600) return;   /* 竖向拖或长按：不处理 */
    if (s_trunc && !s_expanded) {
        s_expanded = true;
        /* The full message can cross the character on a 320px display. Put the read
         * view above Kobi (but below system overlays) so no text gets painted over. */
        lv_obj_t *above = nav_kobi_layer();
        if (above) {
            if (s_t2) lv_obj_set_parent(s_t2, above);
            if (s_t1) lv_obj_set_parent(s_t1, above);
            lv_obj_set_parent(s_box, above);
            s_on_kobi_layer = true;
        }
        layout();
        return;
    }
    char id[12], pg[16]; snprintf(id, sizeof id, "%s", s_id); snprintf(pg, sizeof pg, "%s", s_page);
    kbub_dismiss(id, KB_TAPPED, "tap");
    if (pg[0]) { const kui_page_def_t *d = kui_page_find(pg); if (d) nav_go(d, NULL, VIA_SUB); }
}
void bubble_cancel(void) { if (G.on && s_box && G.moved) anim(s_box, tx_cb, lv_obj_get_style_translate_x(s_box, 0), 0, kui_spring_dur(1), true, NULL); G.on = false; G.moved = false; }
