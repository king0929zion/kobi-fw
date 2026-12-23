/* r2 新增控件与系统级工具：
 * - 无阴影保护（全局主题 + 运行时自检）
 * - 浮层统一关闭（nav_home 时关闭菜单/弹窗/键盘）
 * - 原型 .chip .field .sec .list（首尾 16px 圆角）.bento 卡片
 * - 弹层「弹出」动画：用裁剪容器的位置/尺寸动画代替 scale+opacity（不产生离屏图层） */
#include "kui.h"
#include "src/core/lv_obj_private.h"
#include "src/core/lv_obj_class_private.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* ================= 无阴影 ================= */
static lv_theme_t *s_ns_theme;
static lv_style_t s_ns_style;
static void ns_apply(lv_theme_t *th, lv_obj_t *obj)
{
    (void)th;
    static const lv_state_t ST[] = {LV_STATE_DEFAULT, LV_STATE_PRESSED, LV_STATE_CHECKED, LV_STATE_FOCUSED, LV_STATE_FOCUS_KEY, LV_STATE_EDITED,
                                    LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY, LV_STATE_CHECKED | LV_STATE_PRESSED, LV_STATE_FOCUS_KEY | LV_STATE_EDITED};
    for (size_t i = 0; i < sizeof ST / sizeof ST[0]; i++) {
        lv_obj_add_style(obj, &s_ns_style, LV_PART_MAIN | ST[i]);
        lv_obj_add_style(obj, &s_ns_style, LV_PART_KNOB | ST[i]);
        lv_obj_add_style(obj, &s_ns_style, LV_PART_INDICATOR | ST[i]);
        lv_obj_add_style(obj, &s_ns_style, LV_PART_ITEMS | ST[i]);
        lv_obj_add_style(obj, &s_ns_style, LV_PART_SELECTED | ST[i]);
    }
}
void kui_noshadow_install(void)
{
    lv_display_t *d = lv_display_get_default();
    if (!d || s_ns_theme) return;
    lv_style_init(&s_ns_style);
    lv_style_set_shadow_width(&s_ns_style, 0);
    lv_style_set_shadow_opa(&s_ns_style, LV_OPA_TRANSP);
    lv_style_set_shadow_spread(&s_ns_style, 0);
    lv_style_set_shadow_offset_x(&s_ns_style, 0);
    lv_style_set_shadow_offset_y(&s_ns_style, 0);
    lv_style_set_outline_width(&s_ns_style, 0);
    lv_style_set_outline_opa(&s_ns_style, LV_OPA_TRANSP);
    lv_style_set_outline_pad(&s_ns_style, 0);
    lv_theme_t *base = lv_display_get_theme(d);
    s_ns_theme = lv_theme_create();
    if (base) { lv_theme_copy(s_ns_theme, base); lv_theme_set_parent(s_ns_theme, base); }
    lv_theme_set_apply_cb(s_ns_theme, ns_apply);
    lv_display_set_theme(d, s_ns_theme);
}
/* 自检：遍历对象树，在各部件 × 各状态下读取计算后的样式；返回违规对象数（模拟器截图时调用） */
static int audit_obj(lv_obj_t *o, char *log, size_t cap, size_t *used)
{
    int bad = 0;
    static const lv_part_t PARTS[] = {LV_PART_MAIN, LV_PART_SCROLLBAR, LV_PART_INDICATOR, LV_PART_KNOB, LV_PART_SELECTED, LV_PART_ITEMS, LV_PART_CURSOR};
    static const lv_state_t ST[] = {LV_STATE_DEFAULT, LV_STATE_PRESSED, LV_STATE_CHECKED, LV_STATE_FOCUSED, LV_STATE_FOCUS_KEY, LV_STATE_EDITED, LV_STATE_DISABLED};
    lv_state_t saved = lv_obj_get_state(o);
    bool was_hidden = lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN);
    for (size_t s = 0; s < sizeof ST / sizeof ST[0]; s++) {
        /* 直接改内部状态位读取样式，不触发过渡/重绘 */
        o->state = ST[s] | (saved & LV_STATE_CHECKED);
        lv_obj_refresh_style(o, LV_PART_ANY, LV_STYLE_PROP_ANY);
        for (size_t p = 0; p < sizeof PARTS / sizeof PARTS[0]; p++) {
            int32_t sw = lv_obj_get_style_shadow_width(o, PARTS[p]), so = lv_obj_get_style_shadow_opa(o, PARTS[p]);
            int32_t sp = lv_obj_get_style_shadow_spread(o, PARTS[p]);
            int32_t ow = lv_obj_get_style_outline_width(o, PARTS[p]), oo = lv_obj_get_style_outline_opa(o, PARTS[p]);
            bool sh = (sw > 0 || sp > 0) && so > 0, ol = ow > 0 && oo > 0;
            if (sh || ol) {
                bad++;
                if (*used + 96 < cap) *used += (size_t)snprintf(log + *used, cap - *used, "  %s 部件0x%x 状态0x%x：shadow w=%d spread=%d opa=%d outline w=%d opa=%d\n",
                                                              lv_obj_get_class(o)->name ? lv_obj_get_class(o)->name : "obj", (unsigned)PARTS[p], (unsigned)ST[s], (int)sw, (int)sp, (int)so, (int)ow, (int)oo);
            }
        }
    }
    o->state = saved;
    lv_obj_refresh_style(o, LV_PART_ANY, LV_STYLE_PROP_ANY);
    (void)was_hidden;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) bad += audit_obj(lv_obj_get_child(o, (int32_t)i), log, cap, used);
    return bad;
}
int kui_shadow_audit(char *log, size_t cap, int *nobj)
{
    size_t used = 0; if (cap) log[0] = 0;
    int bad = audit_obj(lv_screen_active(), log, cap, &used);
    bad += audit_obj(lv_layer_top(), log, cap, &used);
    if (nobj) {
        /* 统计对象数 */
        int n = 0; lv_obj_t *stack[512]; int sp = 0; stack[sp++] = lv_screen_active();
        while (sp) { lv_obj_t *o = stack[--sp]; n++; for (uint32_t i = 0; i < lv_obj_get_child_count(o) && sp < 511; i++) stack[sp++] = lv_obj_get_child(o, (int32_t)i); }
        *nobj = n;
    }
    return bad;
}

/* ================= 浮层 ================= */
void kui_overlays_close(void)
{
    lv_obj_t *ov = nav_overlay();
    if (!ov) return;
    if (kui_keyboard_is_open()) kui_keyboard_close();
    for (int32_t i = (int32_t)lv_obj_get_child_count(ov) - 1; i >= 0; i--) {
        lv_obj_t *c = lv_obj_get_child(ov, i);
        if (lv_obj_has_flag(c, KUI_FLAG_MODAL)) lv_obj_delete(c);
    }
}

/* ================= 弹出 / 收起动画（原型 dialog / popMenu 的 scale+opacity → 裁剪容器展开） ================= */
typedef struct { lv_obj_t *clip, *panel, *scrim; lv_area_t fin; int ox, oy; float s0; uint8_t scrim_opa; float p; bool closing; } pop_t;
static void pop_apply(pop_t *q, float p)
{
    q->p = p;
    float s = q->s0 + (1 - q->s0) * p;
    int w = lv_area_get_width(&q->fin), h = lv_area_get_height(&q->fin);
    int nw = (int)(w * s + .5f), nh = (int)(h * s + .5f);
    /* 以 (ox,oy) 为原点缩放外框 */
    int x = (int)(q->ox + (q->fin.x1 - q->ox) * s), y = (int)(q->oy + (q->fin.y1 - q->oy) * s);
    lv_obj_set_pos(q->clip, x, y); lv_obj_set_size(q->clip, LV_MAX(1, nw), LV_MAX(1, nh));
    /* 面板内容不缩放，只随裁剪框展开；让内容相对原点保持不动 */
    lv_obj_set_pos(q->panel, q->fin.x1 - x, q->fin.y1 - y);
    if (q->scrim && q->scrim_opa) lv_obj_set_style_bg_opa(q->scrim, (lv_opa_t)(LV_CLAMP(0, p, 1) * q->scrim_opa), 0);
}
static void pop_exec(void *v, int32_t x) { pop_apply((pop_t *)v, x / 1024.f); }
static void pop_done(lv_anim_t *a)
{
    pop_t *q = (pop_t *)a->var;
    if (q->closing) { lv_obj_delete(q->scrim ? q->scrim : q->clip); return; }
    /* 完成后把面板移回去，去掉裁剪容器 */
    lv_obj_t *parent = lv_obj_get_parent(q->clip);
    lv_obj_set_parent(q->panel, parent);
    lv_obj_set_pos(q->panel, q->fin.x1, q->fin.y1);
    lv_obj_delete(q->clip);
    q->clip = NULL;
}
static void pop_free(lv_event_t *e) { pop_t *q = (pop_t *)lv_event_get_user_data(e); lv_anim_delete(q, NULL); lv_free(q); }
void kui_pop_open(lv_obj_t *panel, lv_obj_t *scrim, int ox, int oy, float s0)
{
    lv_obj_update_layout(panel);
    pop_t *q = (pop_t *)lv_malloc(sizeof(pop_t));
    memset(q, 0, sizeof *q);
    q->panel = panel; q->scrim = scrim; q->s0 = s0;
    lv_obj_t *parent = lv_obj_get_parent(panel);
    q->fin.x1 = lv_obj_get_x(panel); q->fin.y1 = lv_obj_get_y(panel);
    q->fin.x2 = q->fin.x1 + lv_obj_get_width(panel) - 1; q->fin.y2 = q->fin.y1 + lv_obj_get_height(panel) - 1;
    q->ox = LV_CLAMP(q->fin.x1, ox, q->fin.x2); q->oy = LV_CLAMP(q->fin.y1, oy, q->fin.y2);
    q->scrim_opa = scrim ? lv_obj_get_style_bg_opa(scrim, 0) : 0;
    /* 固定面板尺寸（避免 LV_SIZE_CONTENT / 居中对齐在换父对象后重新计算） */
    lv_obj_set_size(panel, lv_obj_get_width(panel), lv_obj_get_height(panel));
    lv_obj_set_align(panel, LV_ALIGN_DEFAULT);
    q->clip = kui_obj(parent);
    lv_obj_set_style_radius(q->clip, 0, 0);
    lv_obj_set_parent(panel, q->clip);
    lv_obj_add_event_cb(scrim ? scrim : panel, pop_free, LV_EVENT_DELETE, q);
    pop_apply(q, 0);
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, q); lv_anim_set_exec_cb(&a, pop_exec);
    lv_anim_set_values(&a, 0, 1024); lv_anim_set_duration(&a, kui_spring_dur(1));
    lv_anim_set_path_cb(&a, kui_spring_path_def);
    lv_anim_set_completed_cb(&a, pop_done);
    lv_anim_start(&a);
}

/* ================= .sec 分组标题 ================= */
lv_obj_t *kui_sec(lv_obj_t *parent, const char *t)
{
    lv_obj_t *l = kui_label(parent, t, &kobi_font_b11, T.primary);
    /* r3.2：原型 .sec 11px/600、padding 8 20 4、行高 1.35 → 总高 26.8；文字基线距顶约 17px（量尺校正） */
    lv_obj_set_style_pad_left(l, 10, 0); lv_obj_set_style_pad_top(l, 17 - (kobi_font_b11.line_height - kobi_font_b11.base_line), 0);
    lv_obj_set_style_pad_bottom(l, 27 - 17 - kobi_font_b11.base_line, 0);
    return l;
}

/* ================= .list：行间距 2px，首行上圆角 16、末行下圆角 16（其余 6） =================
 * LVGL 不支持每角不同圆角：行本身用 16px，再在「平直」的一侧垫一块 6px 圆角的同色块。 */
static void patch_state(lv_event_t *e)
{
    lv_obj_t *row = lv_event_get_current_target(e);
    lv_obj_t *pt = (lv_obj_t *)lv_event_get_user_data(e);
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) lv_obj_add_state(pt, LV_STATE_PRESSED);
    else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) lv_obj_remove_state(pt, LV_STATE_PRESSED);
    (void)row;
}
static void add_patch(lv_obj_t *row, bool top_half)
{
    lv_obj_update_layout(row);
    int h = lv_obj_get_height(row), w = lv_obj_get_width(row);
    lv_obj_t *pt = kui_obj(row);
    lv_obj_add_flag(pt, LV_OBJ_FLAG_IGNORE_LAYOUT | LV_OBJ_FLAG_FLOATING);
    lv_obj_remove_flag(pt, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(pt, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_size(pt, w, h / 2);
    lv_obj_align(pt, top_half ? LV_ALIGN_TOP_LEFT : LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_radius(pt, 6, 0);
    lv_obj_set_style_bg_color(pt, lv_obj_get_style_bg_color(row, 0), 0);
    lv_obj_set_style_bg_opa(pt, lv_obj_get_style_bg_opa(row, 0), 0);
    lv_color_t pc = lv_obj_get_style_bg_color(row, LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(pt, pc, LV_STATE_PRESSED);
    lv_obj_set_style_radius(pt, 14, LV_STATE_PRESSED);
    lv_obj_set_style_transition(pt, kui_tr_fast(), 0);
    lv_obj_set_style_transition(pt, kui_tr_fast(), LV_STATE_PRESSED);
    lv_obj_move_to_index(pt, 0);   /* 画在内容下面 */
    if (lv_obj_has_flag(row, LV_OBJ_FLAG_CLICKABLE)) {
        lv_obj_add_event_cb(row, patch_state, LV_EVENT_PRESSED, pt);
        lv_obj_add_event_cb(row, patch_state, LV_EVENT_RELEASED, pt);
        lv_obj_add_event_cb(row, patch_state, LV_EVENT_PRESS_LOST, pt);
    }
}
/* 对 parent 的子对象 [from, to) 视为一组列表行，补首尾圆角 */
void kui_list_round(lv_obj_t *parent, int from, int to)
{
    int n = (int)lv_obj_get_child_count(parent);
    if (to < 0 || to > n) to = n;
    if (to - from <= 0) return;
    lv_obj_t *first = lv_obj_get_child(parent, from), *last = lv_obj_get_child(parent, to - 1);
    if (first == last) { lv_obj_set_style_radius(first, 16, 0); return; }
    lv_obj_set_style_radius(first, 16, 0); add_patch(first, false);
    lv_obj_set_style_radius(last, 16, 0); add_patch(last, true);
}
/* 列表容器：返回一个纵向 flex 容器（gap 2，宽 100%） */
lv_obj_t *kui_list(lv_obj_t *parent)
{
    lv_obj_t *l = kui_obj(parent);
    lv_obj_set_size(l, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(l, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(l, 2, 0);
    return l;
}
void kui_list_done(lv_obj_t *list) { kui_list_round(list, 0, -1); }

/* ================= .chip ================= */
lv_obj_t *kui_chip(lv_obj_t *parent, const char *txt, bool on, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = kui_obj(parent);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 32);
    lv_obj_set_style_pad_hor(b, 10, 0); lv_obj_set_style_min_width(b, 45, 0);   /* r3.2：原型 .chip 11.5px/600，两字芯片宽 45 */
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, 4, 0);
    lv_obj_set_style_radius(b, on ? 16 : 10, 0);
    lv_obj_set_style_radius(b, 6, LV_STATE_PRESSED);
    lv_color_t fg = on ? T.on_secondary_c : T.on_surface_var;
    if (on) { lv_obj_set_style_bg_color(b, T.secondary_c, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0); }
    else { lv_obj_set_style_border_width(b, 1, 0); lv_obj_set_style_border_color(b, T.outline_var, 0); lv_obj_set_style_bg_color(b, T.on_surface, LV_STATE_PRESSED); lv_obj_set_style_bg_opa(b, 20, LV_STATE_PRESSED); }
    lv_obj_set_style_transition(b, kui_tr_fast(), 0);
    lv_obj_set_style_transition(b, kui_tr_fast(), LV_STATE_PRESSED);
    if (on) kui_icon(b, "check", 14, fg);
    kui_label(b, txt, &kobi_font_b11, fg);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

/* ================= .field（标签 + 值 + 可选右侧文字按钮） ================= */
lv_obj_t *kui_field(lv_obj_t *parent, const char *label, const char *value, bool placeholder, const char *action, lv_event_cb_t cb, void *ud, lv_event_cb_t act_cb)
{
    lv_obj_t *f = kui_obj(parent);
    lv_obj_add_flag(f, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(f, lv_pct(100), 40);
    lv_obj_set_style_radius(f, 12, 0);
    lv_obj_set_style_bg_color(f, T.sc_high, 0); lv_obj_set_style_bg_opa(f, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(f, T.sc_highest, LV_STATE_PRESSED);
    lv_obj_set_style_pad_hor(f, 12, 0);
    lv_obj_t *lb = kui_label(f, label, &kobi_font_b10, T.on_surface_var); lv_obj_set_pos(lb, 0, 4);
    lv_obj_t *v = kui_label(f, value, &kobi_font_r12, T.on_surface);
    if (placeholder) lv_obj_set_style_text_opa(v, 178, 0), lv_obj_set_style_text_color(v, T.on_surface_var, 0);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    lv_obj_set_width(v, action ? 200 : 272);
    lv_obj_set_pos(v, 0, 19);
    if (action) {
        lv_obj_t *a = kui_btn(f, NULL, action, BTN_TEXT, act_cb, ud);
        lv_obj_set_height(a, 28); lv_obj_set_style_pad_hor(a, 6, 0);
        lv_obj_align(a, LV_ALIGN_RIGHT_MID, 6, 0);
    }
    if (cb) lv_obj_add_event_cb(f, cb, LV_EVENT_CLICKED, ud);
    return f;
}

/* ================= Bento 卡片（原型 .bento .bcard） ================= */
void kui_ccol(char c, lv_color_t *bg, lv_color_t *fg)
{
    switch (c) {
    case 'p': *bg = T.primary_c; *fg = T.on_primary_c; break;
    case 's': *bg = T.secondary_c; *fg = T.on_secondary_c; break;
    case 't': *bg = T.tertiary_c; *fg = T.on_tertiary_c; break;
    case 'a': *bg = T.apricot_c; *fg = T.on_apricot_c; break;
    case 'r': *bg = T.rose_c; *fg = T.on_rose_c; break;
    default: *bg = T.sc_high; *fg = T.on_surface; break;
    }
}
static void bc_click(lv_event_t *e) { nav_go((const kui_page_def_t *)lv_event_get_user_data(e), NULL, VIA_SUB); }
lv_obj_t *kui_bcard(lv_obj_t *parent, const char *icon, const char *name, char c, const kui_page_def_t *pg, int x, int y, int w, int h, bool row)
{
    lv_color_t bg, fg; kui_ccol(c, &bg, &fg);
    lv_obj_t *b = kui_obj(parent);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(b, x, y); lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, 20, 0);
    lv_obj_set_style_radius(b, 12, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(b, bg, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_mix(fg, bg, 20), LV_STATE_PRESSED);
    lv_obj_set_style_transition(b, kui_tr_fast(), 0);
    lv_obj_set_style_transition(b, kui_tr_fast(), LV_STATE_PRESSED);
    lv_obj_t *ic = kui_icon(b, icon, row ? 22 : 24, fg);
    lv_obj_t *nm = kui_label(b, name, &kobi_font_b13, fg);
    if (row) { lv_obj_align(ic, LV_ALIGN_LEFT_MID, 14, 0); lv_obj_align(nm, LV_ALIGN_LEFT_MID, 14 + 22 + 10, 0); }
    else { lv_obj_set_pos(ic, 12, 11); lv_obj_align(nm, LV_ALIGN_BOTTOM_LEFT, 12, -10); }
    if (pg) lv_obj_add_event_cb(b, bc_click, LV_EVENT_CLICKED, (void *)pg);
    return b;
}
/* 原型 bento(items, cols, rows, {row, h, center})：body 从 y=40 起，padding 6 12 12，gap 8 */
void kui_bento(lv_obj_t *root, const char *const *icons, const char *const *names, const char *cols_c, const kui_page_def_t *const *pgs, int n, int cols, int rows, bool row, int fixed_h, bool center)
{
    int top = 40 + 6, W = 320 - 24, H = 240 - 40 - 6 - 12;
    int cw = (W - 8 * (cols - 1)) / cols;
    int ch = fixed_h ? fixed_h : (H - 8 * (rows - 1)) / rows;
    int total = rows * ch + 8 * (rows - 1);
    int y0 = center ? top + (H - total) / 2 : top;
    for (int i = 0; i < n; i++) {
        int cx = i % cols, cy = i / cols;
        int w = cx == cols - 1 ? W - cx * (cw + 8) : cw;
        kui_bcard(root, icons[i], names[i], cols_c[i], pgs[i], 12 + cx * (cw + 8), y0 + cy * (ch + 8), w, ch, row);
    }
}

/* ================= 通用对话框（原型 dialog()：标题 / 正文 / 自定义内容 / 多个按钮） ================= */
typedef struct { void (*cb)(int, void *); void *ud; lv_obj_t *scrim; } dlg_t;
static void dlg_free(lv_event_t *e) { lv_free(lv_event_get_user_data(e)); }
static void dlg_btn(lv_event_t *e)
{
    dlg_t *d = (dlg_t *)lv_event_get_user_data(e);
    int idx = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
    void (*cb)(int, void *) = d->cb; void *ud = d->ud;
    d->cb = NULL;
    lv_obj_delete_async(d->scrim);
    if (cb) cb(idx, ud);
}
static void dlg_scrim(lv_event_t *e)
{
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) return;
    dlg_t *d = (dlg_t *)lv_event_get_user_data(e);
    void (*cb)(int, void *) = d->cb; void *ud = d->ud;
    d->cb = NULL;
    lv_obj_delete_async(d->scrim);
    if (cb) cb(-1, ud);
}
void kui_tap_point(int *x, int *y)
{
    lv_indev_t *in = lv_indev_get_next(NULL);
    lv_point_t p = {160, 120};
    if (in) lv_indev_get_point(in, &p);
    *x = p.x; *y = p.y;
}
lv_obj_t *kui_dialog(const char *title, const char *text, const char *const *labels, const btn_style_t *styles, int n, void (*cb)(int, void *), void *ud)
{
    dlg_t *d = (dlg_t *)lv_malloc(sizeof(dlg_t));
    d->cb = cb; d->ud = ud;
    lv_obj_t *sc = kui_obj(nav_overlay());
    d->scrim = sc;
    lv_obj_set_size(sc, KUI_W, KUI_H);
    lv_obj_add_flag(sc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(sc, KUI_FLAG_MODAL);
    lv_obj_add_event_cb(sc, dlg_free, LV_EVENT_DELETE, d);
    lv_obj_add_event_cb(sc, dlg_scrim, LV_EVENT_CLICKED, d);
    lv_obj_set_style_bg_color(sc, T.dark ? lv_color_black() : lv_color_hex(0x120C1E), 0);
    lv_obj_set_style_bg_opa(sc, T.dark ? 140 : 97, 0);
    lv_obj_t *p = kui_obj(sc);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(p, 264, LV_SIZE_CONTENT);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, T.sc_high, 0); lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(p, 24, 0);
    lv_obj_set_style_pad_top(p, 16, 0); lv_obj_set_style_pad_hor(p, 16, 0); lv_obj_set_style_pad_bottom(p, 10, 0);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(p, 6, 0);
    if (title && *title) { lv_obj_t *t = kui_label(p, title, &kobi_font_b14, T.on_surface); lv_obj_set_width(t, lv_pct(100)); lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP); }
    if (text && *text) { lv_obj_t *l = kui_label(p, text, F_BODY_M, T.on_surface_var); lv_obj_set_width(l, lv_pct(100)); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_bottom(l, 4, 0); }
    lv_obj_t *content = kui_obj(p);
    lv_obj_set_size(content, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *row = kui_obj(p);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 4, 0);
    for (int i = 0; i < n; i++) {
        lv_obj_t *b = kui_btn(row, NULL, labels[i], styles ? styles[i] : BTN_TEXT, dlg_btn, d);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
    }
    lv_obj_set_user_data(sc, content);
    return sc;
}
void kui_dialog_show(lv_obj_t *scrim)
{
    int x, y; kui_tap_point(&x, &y);
    lv_obj_t *p = lv_obj_get_child(scrim, 0);
    kui_pop_open(p, scrim, x, y, .72f);
}

/* ================= 连接式按钮组（原型 .bgroup）：首项左 17 右 6、末项左 6 右 17、选中项全 17 ================= */
typedef struct { lv_obj_t *row; const char *const *labels; const char *const *icons; int n, sel, h, icon_sz; unsigned clicks_active; void (*cb)(int); } seg_t;
static void seg_draw(seg_t *g);
static void seg_click(lv_event_t *e)
{
    seg_t *g = (seg_t *)lv_event_get_user_data(e);
    int i = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
    /* The callback can synchronously rebuild the page and delete this row. */
    ++g->clicks_active;
    g->sel = i;
    if (g->cb) g->cb(i);
    if (g->row) seg_draw(g);
    if (--g->clicks_active == 0 && !g->row) lv_free(g);
}
static void side_patch(lv_obj_t *b, bool right_side, lv_color_t bg, lv_color_t pressed)
{
    lv_obj_t *pt = kui_obj(b);
    lv_obj_add_flag(pt, LV_OBJ_FLAG_IGNORE_LAYOUT | LV_OBJ_FLAG_FLOATING | LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_size(pt, lv_pct(50), lv_pct(100));
    lv_obj_align(pt, right_side ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_radius(pt, 6, 0);
    lv_obj_set_style_bg_color(pt, bg, 0); lv_obj_set_style_bg_opa(pt, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(pt, pressed, LV_STATE_PRESSED);
    lv_obj_move_to_index(pt, 0);
    lv_obj_add_event_cb(b, patch_state, LV_EVENT_PRESSED, pt);
    lv_obj_add_event_cb(b, patch_state, LV_EVENT_RELEASED, pt);
    lv_obj_add_event_cb(b, patch_state, LV_EVENT_PRESS_LOST, pt);
}
static void seg_draw(seg_t *g)
{
    lv_obj_clean(g->row);
    for (int i = 0; i < g->n; i++) {
        bool on = i == g->sel;
        lv_obj_t *b = kui_obj(g->row);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_height(b, g->h); lv_obj_set_flex_grow(b, 1);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
        lv_color_t bg = on ? T.primary : T.sc_high, fg = on ? T.on_primary : T.on_surface;
        lv_color_t pc = lv_color_mix(fg, bg, 31);
        lv_obj_set_style_radius(b, on || i == 0 || i == g->n - 1 ? g->h / 2 : 6, 0);
        lv_obj_set_style_radius(b, 10, LV_STATE_PRESSED);
        lv_obj_set_style_bg_color(b, bg, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(b, pc, LV_STATE_PRESSED);
        lv_obj_set_style_transition(b, kui_tr_fast(), 0); lv_obj_set_style_transition(b, kui_tr_fast(), LV_STATE_PRESSED);
        if (!on && g->n > 1 && (i == 0 || i == g->n - 1)) side_patch(b, i == 0, bg, pc);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(b, 5, 0);
        if (on && !g->icons) kui_icon(b, "check", g->icon_sz, fg);
        if (g->icons && g->icons[i]) kui_icon(b, g->icons[i], g->icon_sz, fg);
        kui_label(b, g->labels[i], &kobi_font_b12, fg);
        lv_obj_add_event_cb(b, seg_click, LV_EVENT_CLICKED, g);
    }
}
static void seg_free(lv_event_t *e)
{
    seg_t *g = (seg_t *)lv_event_get_user_data(e);
    g->row = NULL;
    if (g->clicks_active == 0) lv_free(g);
}
lv_obj_t *kui_seg(lv_obj_t *parent, const char *const *labels, const char *const *icons, int n, int sel, int h, void (*cb)(int))
{
    seg_t *g = (seg_t *)lv_malloc(sizeof(seg_t));
    g->labels = labels; g->icons = icons; g->n = n; g->sel = sel; g->h = h; g->cb = cb; g->icon_sz = icons ? 16 : 15;
    g->clicks_active = 0;
    g->row = kui_obj(parent);
    lv_obj_set_size(g->row, lv_pct(100), h);
    lv_obj_set_flex_flow(g->row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(g->row, 2, 0);
    lv_obj_add_event_cb(g->row, seg_free, LV_EVENT_DELETE, g);
    seg_draw(g);
    return g->row;
}
