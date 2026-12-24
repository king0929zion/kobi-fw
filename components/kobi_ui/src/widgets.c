/* M3E 控件（对应原型 style.css 的 .ib .btn .bar .sw .sld .row 等） */
#include "kui.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

kobi_settings_t g_set;

uint32_t kui_ms(void) { return lv_tick_get(); }
float kui_now(void) { return lv_tick_get() / 1000.f; }
float kui_rnd(float a, float b) { return a + (b - a) * (float)rand() / (float)RAND_MAX; }

/* ---------- 共享样式：按压形变 = 原型 CSS 的弹簧缓动（core.js springEasing） ----------
 * fast {k:1400,z:.62} 350 ms（圆角、尺寸，带约 7% 回弹）；颜色用不回弹的同时长曲线（LVGL 颜色插值不能越界）。
 * 不再过渡 transform_scale：缩放会让 LVGL 生成离屏图层，C5 无 GPU，按压缩放改为只做圆角形变。 */
static lv_style_transition_dsc_t s_tr_fast;
static const lv_style_prop_t s_tr_props[] = {LV_STYLE_RADIUS, LV_STYLE_BG_COLOR, LV_STYLE_WIDTH, LV_STYLE_HEIGHT, LV_STYLE_TEXT_COLOR, LV_STYLE_IMAGE_RECOLOR, 0};
static bool s_tr_init;
#define SPN 64
static int16_t s_spr_tab[3][SPN + 1];   /* fast def slow，值 ×1024 */
static const uint16_t s_spr_dur[3] = {350, 400, 550};
static void spr_tables(void)
{
    static const float K[3] = {1400, 700, 300}, Z[3] = {.62f, .78f, .85f};
    for (int s = 0; s < 3; s++) {
        float x = 0, v = 0, c = 2 * Z[s] * sqrtf(K[s]), T = s_spr_dur[s] / 1000.f, h = 1 / 2400.f, t = 0;
        for (int i = 0; i <= SPN; i++) {
            float tt = T * i / SPN;
            while (t < tt) { float f = -K[s] * (x - 1) - c * v; v += f * h; x += v * h; t += h; }
            s_spr_tab[s][i] = (int16_t)(x * 1024);
        }
        s_spr_tab[s][SPN] = 1024;
    }
}
int32_t kui_spring_value(int kind, int32_t t_ms)   /* 0..1024（可略超 1024） */
{
    if (!s_tr_init) { spr_tables(); }
    if (t_ms >= s_spr_dur[kind]) return 1024;
    if (t_ms <= 0) return 0;
    int32_t f = t_ms * SPN * 16 / s_spr_dur[kind]; int i = f / 16, r = f % 16;
    return s_spr_tab[kind][i] + (s_spr_tab[kind][i + 1] - s_spr_tab[kind][i]) * r / 16;
}
uint16_t kui_spring_dur(int kind) { return s_spr_dur[kind]; }
typedef struct { lv_obj_t *obj; lv_style_prop_t prop; } trans_hdr_t;   /* LVGL 9.5 lv_obj_style.c 的 trans_t 头部 */
static int32_t spring_path_k(const lv_anim_t *a, int kind)
{
    int32_t y = kui_spring_value(kind, a->act_time * s_spr_dur[kind] / LV_MAX(1, a->duration));
    lv_style_prop_t pr = a->var ? ((const trans_hdr_t *)a->var)->prop : 0;
    bool color = pr == LV_STYLE_BG_COLOR || pr == LV_STYLE_TEXT_COLOR || pr == LV_STYLE_IMAGE_RECOLOR || pr == LV_STYLE_BORDER_COLOR;
    if (color && y > 1024) y = 1024;
    return a->start_value + (int32_t)(((int64_t)(a->end_value - a->start_value) * y) >> 10);
}
static int32_t spring_path(const lv_anim_t *a) { return spring_path_k(a, 0); }
int32_t kui_spring_path_def(const lv_anim_t *a) { return spring_path_k(a, 1); }
int32_t kui_spring_path_fast(const lv_anim_t *a) { return spring_path_k(a, 0); }
static const lv_style_transition_dsc_t *tr(void)
{
    if (!s_tr_init) {
        spr_tables();
        lv_style_transition_dsc_init(&s_tr_fast, s_tr_props, spring_path, 350, 0, NULL);
        s_tr_init = true;
    }
    return &s_tr_fast;
}
const lv_style_transition_dsc_t *kui_tr_fast(void) { return tr(); }

lv_obj_t *kui_obj(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

/* r4.0 字号：正文字体按像素取（r15 / r16 只含常用字，其余字形经 .fallback 回退到 r15x / r16x，生僻字也不缺） */
const lv_font_t *kui_font_px(int px)
{
    switch (px) {
    case 11: return &kobi_font_r11;
    case 12: return &kobi_font_r12;
    case 15: return &kobi_font_r15;
    case 16: return &kobi_font_r16;
    default: return &kobi_font_r13;
    }
}
lv_obj_t *kui_label(lv_obj_t *parent, const char *txt, const lv_font_t *f, lv_color_t c)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt ? txt : "");
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, c, 0);
    return l;
}

/* ---------- 图标（A8 位图，按主题着色） ---------- */
#include "icon_unpack.h"
/* LVGL owns each image. Share its decoded map only while at least one widget uses it. */
typedef struct icon {
    lv_image_dsc_t image;
    struct icon *next;
    const uint8_t *source;
    unsigned refs;
    uint8_t data[];
} icon_t;
static icon_t *live_icons;
static void icon_release(const void *src)
{
    if (!src) return;
    for (icon_t **p=&live_icons; *p; p=&(*p)->next) {
        icon_t *ic=*p;
        if (&ic->image!=src) continue;
        if (--ic->refs==0) {
            *p=ic->next;
            lv_image_cache_drop(&ic->image);
            lv_free(ic);
        }
        return;
    }
}
static void icon_deleted(lv_event_t *e)
{
    icon_release(lv_image_get_src(lv_event_get_target(e)));
}
static void icon_bind(lv_obj_t *img,const uint8_t *src,int side,bool wx)
{
    if (!src) return;
    const void *old=lv_image_get_src(img);
    icon_t *ic=live_icons;
    while (ic && ic->source!=src) ic=ic->next;
    if (!ic) {
        size_t stride=(size_t)side*(wx?4:1), n=stride*side;
        ic=lv_malloc(sizeof *ic+n);
        if (!ic) return;
        memset(ic,0,sizeof *ic);
        if (!icon_unpack(src,ic->data,n)) { lv_free(ic); return; }
        ic->source=src;
        ic->image.header.magic=LV_IMAGE_HEADER_MAGIC;
        ic->image.header.cf=wx?LV_COLOR_FORMAT_ARGB8888:LV_COLOR_FORMAT_A8;
        ic->image.header.w=ic->image.header.h=side;
        ic->image.header.stride=stride;
        ic->image.data=ic->data;
        ic->image.data_size=n;
        ic->next=live_icons;
        live_icons=ic;
    }
    if (old==&ic->image) return;
    ic->refs++;
    lv_image_set_src(img,&ic->image);
    if (lv_image_get_src(img)==&ic->image) icon_release(old);
    else icon_release(&ic->image);
}
void kui_icon_set(lv_obj_t *img,const char *name,int size)
{
    const uint8_t *m=kobi_icon_a8(name,size);
    if (!m) {
        static const int sizes[]={11,12,14,16,18,20,22,24,26};
        int best=-1;
        for (unsigned i=0;i<sizeof sizes/sizeof sizes[0];i++)
            if ((best<0 || abs(sizes[i]-size)<abs(best-size)) && kobi_icon_a8(name,sizes[i])) best=sizes[i];
        if (best<0) return;
        size=best;
        m=kobi_icon_a8(name,size);
    }
    icon_bind(img,m,size,false);
}
lv_obj_t *kui_icon(lv_obj_t *parent,const char *name,int size,lv_color_t c)
{
    lv_obj_t *img=lv_image_create(parent);
    lv_obj_add_event_cb(img,icon_deleted,LV_EVENT_DELETE,NULL);
    kui_icon_set(img,name,size);
    lv_obj_set_size(img,size,size);
    lv_obj_set_style_image_recolor(img,c,0);
    lv_obj_set_style_image_recolor_opa(img,LV_OPA_COVER,0);
    lv_obj_remove_flag(img,LV_OBJ_FLAG_CLICKABLE);
    return img;
}
lv_obj_t *kui_wx_icon(lv_obj_t *parent,const char *kind,int size)
{
    lv_obj_t *img=lv_image_create(parent);
    lv_obj_add_event_cb(img,icon_deleted,LV_EVENT_DELETE,NULL);
    icon_bind(img,kobi_wx_argb(kind,size,T.dark),size,true);
    lv_obj_set_size(img,size,size);
    return img;
}

/* ---------- 图标按钮 .ib ---------- */
lv_obj_t *kui_ibtn(lv_obj_t *parent, const char *icon, int isz, ib_style_t st, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, 36, 36);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_radius(b, st == IB_SEL ? 12 : 10, LV_STATE_PRESSED);
    lv_color_t fg = T.on_surface_var;
    if (st == IB_TONAL) { lv_obj_set_style_bg_color(b, T.sc_high, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0); fg = T.on_surface; }
    else if (st == IB_FILLED) { lv_obj_set_style_bg_color(b, T.primary, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0); fg = T.on_primary; }
    else if (st == IB_SEL) { lv_obj_set_style_bg_color(b, T.primary_c, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0); lv_obj_set_style_radius(b, 12, 0); fg = T.on_primary_c; }
    else { lv_obj_set_style_bg_color(b, fg, LV_STATE_PRESSED); lv_obj_set_style_bg_opa(b, 31, LV_STATE_PRESSED); }
    if (st != IB_PLAIN) { lv_obj_set_style_bg_color(b, lv_color_mix(fg, st == IB_TONAL ? T.sc_high : st == IB_FILLED ? T.primary : T.primary_c, 31), LV_STATE_PRESSED); }
    lv_obj_set_style_transition(b, tr(), 0);
    lv_obj_set_style_transition(b, tr(), LV_STATE_PRESSED);
    lv_obj_t *ic = kui_icon(b, icon, isz, fg);
    lv_obj_center(ic);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_set_ext_click_area(b, 4);
    return b;
}

/* ---------- 药丸按钮 .btn ---------- */
lv_obj_t *kui_btn(lv_obj_t *parent, const char *icon, const char *txt, btn_style_t st, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_height(b, 34);
    lv_obj_set_width(b, LV_SIZE_CONTENT);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(b, 17, 0);
    lv_obj_set_style_radius(b, 9, LV_STATE_PRESSED);
    lv_obj_set_style_pad_hor(b, st == BTN_TEXT ? 10 : 15, 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, 6, 0);
    lv_color_t bg = T.primary, fg = T.on_primary; bool fill = true;
    switch (st) {
    case BTN_TONAL: bg = T.secondary_c; fg = T.on_secondary_c; break;
    case BTN_PTONAL: bg = T.primary_c; fg = T.on_primary_c; break;
    case BTN_TEXT: fill = false; fg = T.primary; break;
    case BTN_OUTLINE: fill = false; fg = T.primary; lv_obj_set_style_border_width(b, 1, 0); lv_obj_set_style_border_color(b, T.outline_var, 0); break;
    case BTN_DANGER: bg = T.error; fg = T.on_error; break;
    default: break;
    }
    if (fill) { lv_obj_set_style_bg_color(b, bg, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0); lv_obj_set_style_bg_color(b, lv_color_mix(fg, bg, 31), LV_STATE_PRESSED); }
    else { lv_obj_set_style_bg_color(b, fg, LV_STATE_PRESSED); lv_obj_set_style_bg_opa(b, 31, LV_STATE_PRESSED); }
    lv_obj_set_style_opa(b, 97, LV_STATE_DISABLED);
    lv_obj_set_style_transition(b, tr(), 0);
    lv_obj_set_style_transition(b, tr(), LV_STATE_PRESSED);
    if (icon) kui_icon(b, icon, 16, fg);   /* r3.2：原型 .btn 内图标一律 16px */
    if (txt) { lv_obj_t *l = kui_label(b, txt, F_LABEL, fg); lv_obj_set_style_text_font(l, &kobi_font_b12, 0); }
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}
void kui_btn_set_text(lv_obj_t *btn, const char *txt)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(btn); i++) {
        lv_obj_t *c = lv_obj_get_child(btn, i);
        if (lv_obj_check_type(c, &lv_label_class)) { lv_label_set_text(c, txt); return; }
    }
}

/* ---------- 顶部栏 .bar ---------- */
static void back_cb(lv_event_t *e) { (void)e; nav_back(); }
lv_obj_t *kui_bar(lv_obj_t *page, const char *title, lv_obj_t **right)
{
    lv_obj_t *bar = kui_obj(page);
    lv_obj_set_size(bar, KUI_W, 40);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(bar, 4, 0);
    lv_obj_set_style_pad_column(bar, 2, 0);
    kui_ibtn(bar, "back", 22, IB_PLAIN, back_cb, NULL);
    lv_obj_t *t = kui_label(bar, title, F_TITLE_M, T.on_surface);
    lv_obj_set_flex_grow(t, 1);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_style_pad_left(t, 2, 0);
    /* r3.2：原型 .ttl 14.5px 在 x=42、文字基线比 LVGL 居中结果高 1px（逐页量尺一致：右 1、上 1） */
    lv_obj_set_style_translate_x(t, 1, 0); lv_obj_set_style_translate_y(t, -1, 0);
    if (right) {
        lv_obj_t *r = kui_obj(bar);
        lv_obj_set_size(r, LV_SIZE_CONTENT, 36);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        *right = r;
    }
    return bar;
}

lv_obj_t *kui_scroll_body(lv_obj_t *page, int top)
{
    lv_obj_t *b = lv_obj_create(page);
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, 0, top);
    lv_obj_set_size(b, KUI_W, KUI_H - top);
    lv_obj_set_scroll_dir(b, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(b, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(b, 2, 0);
    lv_obj_set_style_pad_hor(b, 10, 0);
    lv_obj_set_style_pad_bottom(b, 10, 0);
    return b;
}

/* ---------- 开关 .sw ---------- */
static void sw_apply(lv_obj_t *sw, bool on)
{
    lv_obj_t *knob = lv_obj_get_child(sw, 0);
    lv_obj_t *chk = lv_obj_get_child(knob, 0);
    if (on) {
        lv_obj_set_style_bg_color(sw, T.primary, 0); lv_obj_set_style_border_width(sw, 0, 0);
        lv_obj_set_size(knob, 20, 20); lv_obj_set_pos(knob, 31 - 10, 3);
        lv_obj_set_style_bg_color(knob, T.on_primary, 0);
        lv_obj_remove_flag(chk, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_set_style_bg_color(sw, T.sc_highest, 0); lv_obj_set_style_border_width(sw, 2, 0);
        lv_obj_set_size(knob, 12, 12); lv_obj_set_pos(knob, 13 - 6 - 2, 13 - 6 - 2);
        lv_obj_set_style_bg_color(knob, T.outline, 0);
        lv_obj_add_flag(chk, LV_OBJ_FLAG_HIDDEN);
    }
}
static void sw_click(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_current_target(e);
    bool on = !lv_obj_has_state(sw, LV_STATE_CHECKED);
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED); else lv_obj_remove_state(sw, LV_STATE_CHECKED);
    sw_apply(sw, on);
    lv_obj_send_event(sw, LV_EVENT_VALUE_CHANGED, NULL);
}
lv_obj_t *kui_switch(lv_obj_t *parent, bool on, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *sw = lv_obj_create(parent);
    lv_obj_remove_style_all(sw);
    lv_obj_set_size(sw, 44, 26);
    lv_obj_remove_flag(sw, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(sw, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(sw, 13, 0);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(sw, T.outline, 0);
    lv_obj_t *knob = kui_obj(sw);
    lv_obj_add_flag(knob, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_style_radius(knob, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(knob, LV_OPA_COVER, 0);
    lv_obj_t *chk = kui_icon(knob, "check", 16, T.primary);
    lv_obj_center(chk);
    lv_obj_set_ext_click_area(sw, 8);
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    sw_apply(sw, on);
    lv_obj_add_event_cb(sw, sw_click, LV_EVENT_CLICKED, NULL);
    if (cb) lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, ud);
    return sw;
}

/* ---------- 滑块 .sld ---------- */
typedef struct { int v; lv_obj_t *a, *b, *hd, *ic, *stop; int w; } sld_t;
static void sld_draw(lv_obj_t *s)
{
    sld_t *d = (sld_t *)lv_obj_get_user_data(s);
    int W = d->w, x = 6 + (W - 12) * d->v / 100;
    lv_obj_set_width(d->a, LV_MAX(0, x - 5));
    lv_obj_set_width(d->b, LV_MAX(0, W - x - 5));
    lv_obj_set_x(d->b, W - LV_MAX(0, W - x - 5));
    bool drag = lv_obj_has_state(s, LV_STATE_PRESSED);
    lv_obj_set_width(d->hd, drag ? 2 : 4);
    lv_obj_set_x(d->hd, x - (drag ? 1 : 2));
    if (d->ic) lv_obj_set_style_image_recolor(d->ic, x < 32 ? T.on_secondary_c : T.on_primary, 0);
}
static void sld_ev(lv_event_t *e)
{
    lv_obj_t *s = lv_event_get_current_target(e);
    sld_t *d = (sld_t *)lv_obj_get_user_data(s);
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_DELETE) { lv_free(d); return; }
    if (c == LV_EVENT_PRESSED || c == LV_EVENT_PRESSING) {
        lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
        lv_area_t a; lv_obj_get_coords(s, &a);
        int v = (p.x - a.x1 - 6) * 100 / LV_MAX(1, d->w - 12);
        v = LV_CLAMP(0, v, 100);
        if (c == LV_EVENT_PRESSING && d->v == v) return;
        d->v = v;
        sld_draw(s);
        lv_obj_send_event(s, LV_EVENT_VALUE_CHANGED, NULL);
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        sld_draw(s);
        lv_obj_send_event(s, LV_EVENT_READY, NULL);
    }
}
lv_obj_t *kui_slider(lv_obj_t *parent, int w, int v, const char *icon, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *s = lv_obj_create(parent);
    lv_obj_remove_style_all(s);
    lv_obj_set_size(s, w, 36);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);
    lv_obj_add_flag(s, LV_OBJ_FLAG_PRESS_LOCK);
    sld_t *d = (sld_t *)lv_malloc(sizeof(sld_t));
    memset(d, 0, sizeof *d);
    d->v = v; d->w = w;
    d->a = kui_obj(s); lv_obj_set_pos(d->a, 0, 7); lv_obj_set_height(d->a, 22);
    lv_obj_set_style_bg_color(d->a, T.primary, 0); lv_obj_set_style_bg_opa(d->a, LV_OPA_COVER, 0); lv_obj_set_style_radius(d->a, 7, 0);
    d->b = kui_obj(s); lv_obj_set_pos(d->b, 0, 7); lv_obj_set_height(d->b, 22);
    lv_obj_set_style_bg_color(d->b, T.secondary_c, 0); lv_obj_set_style_bg_opa(d->b, LV_OPA_COVER, 0); lv_obj_set_style_radius(d->b, 7, 0);
    d->stop = kui_obj(s); lv_obj_set_size(d->stop, 4, 4); lv_obj_set_pos(d->stop, w - 10, 16);
    lv_obj_set_style_bg_color(d->stop, T.primary, 0); lv_obj_set_style_bg_opa(d->stop, LV_OPA_COVER, 0); lv_obj_set_style_radius(d->stop, 2, 0);
    d->hd = kui_obj(s); lv_obj_set_size(d->hd, 4, 34); lv_obj_set_y(d->hd, 1);
    lv_obj_set_style_bg_color(d->hd, T.primary, 0); lv_obj_set_style_bg_opa(d->hd, LV_OPA_COVER, 0); lv_obj_set_style_radius(d->hd, 2, 0);
    if (icon) { d->ic = kui_icon(s, icon, 16, T.on_primary); lv_obj_set_pos(d->ic, 7, 10); }
    lv_obj_set_user_data(s, d);
    lv_obj_add_event_cb(s, sld_ev, LV_EVENT_ALL, NULL);
    if (cb) { lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, ud); lv_obj_add_event_cb(s, cb, LV_EVENT_READY, ud); }
    sld_draw(s);
    return s;
}

/* ---------- 列表行 .row ---------- */
lv_obj_t *kui_row(lv_obj_t *parent, const char *icon, const char *title, const char *value, bool chevron, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_width(r, lv_pct(100));
    lv_obj_set_height(r, 44);   /* 固定行高：内容高 + min_height 时 LVGL flex 不会把单行内容垂直居中 */
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(r, T.sc_low, 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(r, 6, 0);
    lv_obj_set_style_pad_hor(r, 10, 0);
    lv_obj_set_style_pad_ver(r, 6, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, 10, 0);
    if (cb) {
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_radius(r, 14, LV_STATE_PRESSED);
        lv_obj_set_style_bg_color(r, lv_color_mix(T.on_surface, T.sc_low, 18), LV_STATE_PRESSED);
        lv_obj_set_style_transition(r, tr(), 0);
        lv_obj_set_style_transition(r, tr(), LV_STATE_PRESSED);
        lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, ud);
    }
    if (icon) kui_icon(r, icon, 18, T.on_surface_var);
    lv_obj_t *t = kui_label(r, title, F_BODY_M, T.on_surface);
    lv_obj_set_flex_grow(t, 1);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    if (value) { lv_obj_t *v = kui_label(r, value, F_BODY_S, T.on_surface_var); lv_label_set_long_mode(v, LV_LABEL_LONG_DOT); lv_obj_set_style_max_width(v, 150, 0); }
    if (chevron) kui_icon(r, "chev", 18, T.on_surface_var);
    /* 首尾圆角 */
    uint32_t n = lv_obj_get_child_count(parent);
    if (n == 1 || lv_obj_get_child(parent, (int32_t)n - 2) == NULL) {}
    return r;
}

/* ---------- 吐司 ---------- */
static void toast_del(lv_anim_t *a) { lv_obj_delete((lv_obj_t *)a->var); }
static void opa_cb(void *o, int32_t v) { lv_obj_set_style_opa((lv_obj_t *)o, (lv_opa_t)v, 0); }
void kui_toast(const char *txt)
{
    lv_obj_t *t = kui_obj(nav_overlay());
    lv_obj_set_size(t, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(t, T.dark ? T.sc_highest : lv_color_hex(0x313036), 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(t, 12, 0);
    lv_obj_set_style_pad_hor(t, 14, 0); lv_obj_set_style_pad_ver(t, 8, 0);
    kui_label(t, txt, F_BODY_M, T.dark ? T.on_surface : lv_color_hex(0xF4EFF7));
    lv_obj_align(t, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, t); lv_anim_set_exec_cb(&a, opa_cb);
    lv_anim_set_values(&a, 255, 0); lv_anim_set_delay(&a, 1800); lv_anim_set_duration(&a, 300);
    lv_anim_set_completed_cb(&a, toast_del);
    lv_anim_start(&a);
}

/* ---------- 确认弹窗 ---------- */
static void menu_del(lv_event_t *e) { lv_free(lv_event_get_user_data(e)); }
typedef struct { kui_confirm_cb_t cb; void *ud; lv_obj_t *scrim; } conf_t;
static void conf_btn(lv_event_t *e)
{
    conf_t *c = (conf_t *)lv_event_get_user_data(e);
    bool yes = lv_obj_get_user_data(lv_event_get_current_target(e)) != NULL;
    kui_confirm_cb_t cb = c->cb; void *ud = c->ud;
    c->cb = NULL;
    lv_obj_delete_async(c->scrim);
    if (cb) cb(yes, ud);
}
void kui_confirm(const char *title, const char *text, const char *yes, bool danger, kui_confirm_cb_t cb, void *ud)
{
    conf_t *c = (conf_t *)lv_malloc(sizeof(conf_t));
    c->cb = cb; c->ud = ud;
    lv_obj_t *sc = kui_obj(nav_overlay());
    c->scrim = sc;
    lv_obj_set_size(sc, KUI_W, KUI_H);
    lv_obj_add_flag(sc, KUI_FLAG_MODAL);
    lv_obj_add_event_cb(sc, menu_del, LV_EVENT_DELETE, c);
    lv_obj_add_flag(sc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(sc, T.dark ? lv_color_black() : lv_color_hex(0x120C1E), 0);
    lv_obj_set_style_bg_opa(sc, T.dark ? 140 : 97, 0);
    lv_obj_t *d = kui_obj(sc);
    lv_obj_set_size(d, 248, LV_SIZE_CONTENT);
    lv_obj_center(d);
    lv_obj_set_style_bg_color(d, T.sc_high, 0); lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(d, 24, 0);
    lv_obj_set_style_pad_all(d, 16, 0);
    lv_obj_set_flex_flow(d, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(d, 8, 0);
    kui_label(d, title, F_TITLE_M, T.on_surface);
    if (text && *text) { lv_obj_t *l = kui_label(d, text, F_BODY_M, T.on_surface_var); lv_obj_set_width(l, lv_pct(100)); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); }
    lv_obj_t *row = kui_obj(d);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 6, 0);
    lv_obj_t *no = kui_btn(row, NULL, "取消", BTN_TEXT, conf_btn, c);
    lv_obj_set_user_data(no, NULL);
    lv_obj_t *ok = kui_btn(row, NULL, yes ? yes : "确定", danger ? BTN_DANGER : BTN_PTONAL, conf_btn, c);
    lv_obj_set_user_data(ok, (void *)1);
    lv_obj_add_flag(d, LV_OBJ_FLAG_CLICKABLE);
    { int tx, ty; kui_tap_point(&tx, &ty); kui_pop_open(d, sc, tx, ty, .72f); }
}
int kui_slider_get(lv_obj_t *s)
{
    sld_t *d = (sld_t *)lv_obj_get_user_data(s);
    return d ? d->v : 0;
}

/* ---------- 弹出菜单（长按菜单 / 更多菜单） ---------- */
typedef struct { void (*cb)(int, void *); void *ud; lv_obj_t *scrim; } menu_t;
static void menu_item(lv_event_t *e)
{
    menu_t *m = (menu_t *)lv_obj_get_user_data(lv_event_get_current_target(e));
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    void (*cb)(int, void *) = m->cb; void *ud = m->ud;
    m->cb = NULL;
    lv_obj_delete_async(m->scrim);
    if (cb) cb(i, ud);
}
static void menu_scrim(lv_event_t *e)
{
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) return;
    menu_t *m = (menu_t *)lv_obj_get_user_data(lv_event_get_current_target(e));
    m->cb = NULL;
    lv_obj_delete_async(m->scrim);
}

void kui_menu(int x, int y, const char *const *labels, const char *const *icons, int n, int danger_idx, void (*cb)(int, void *), void *ud)
{
    menu_t *m = (menu_t *)lv_malloc(sizeof(menu_t));
    m->cb = cb; m->ud = ud;
    lv_obj_t *sc = kui_obj(nav_overlay());
    m->scrim = sc;
    lv_obj_set_size(sc, KUI_W, KUI_H); lv_obj_add_flag(sc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(sc, KUI_FLAG_MODAL);
    lv_obj_add_event_cb(sc, menu_del, LV_EVENT_DELETE, m);
    lv_obj_set_user_data(sc, m);
    lv_obj_add_event_cb(sc, menu_scrim, LV_EVENT_CLICKED, NULL);
    lv_obj_t *p = kui_obj(sc);
    /* 原型 .menu：sc 底、圆角 16、内边距 4、项高 36（圆角 10，按下 sc-highest + 圆角 14） */
    lv_obj_set_size(p, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_min_width(p, 116, 0);
    int ox = x, oy = y;
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(p, 16, 0); lv_obj_set_style_bg_color(p, T.sc, 0); lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(p, 4, 0);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
    for (int i = 0; i < n; i++) {
        lv_obj_t *r = kui_obj(p); lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(r, LV_SIZE_CONTENT, 36); lv_obj_set_style_pad_left(r, 10, 0); lv_obj_set_style_pad_right(r, 14, 0);
        lv_obj_set_style_min_width(r, 108, 0);
        lv_obj_set_style_radius(r, 10, 0); lv_obj_set_style_radius(r, 14, LV_STATE_PRESSED);
        lv_obj_set_style_bg_color(r, T.sc_highest, LV_STATE_PRESSED); lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_transition(r, kui_tr_fast(), 0); lv_obj_set_style_transition(r, kui_tr_fast(), LV_STATE_PRESSED);
        lv_obj_set_user_data(r, m);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(r, 8, 0);
        lv_color_t c = i == danger_idx ? T.error : T.on_surface;
        if (icons && icons[i] && icons[i][0]) kui_icon(r, icons[i], 18, i == danger_idx ? T.error : T.on_surface_var);
        kui_label(r, labels[i], F_BODY_M, c);
        lv_obj_add_event_cb(r, menu_item, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    /* 位置：限制在屏内（原型 min(max(6,x),320-w-6)），从触点弹出（scale .6→1 → 裁剪框展开） */
    lv_obj_update_layout(p);
    int w = lv_obj_get_width(p), h = lv_obj_get_height(p);
    int px = LV_MIN(LV_MAX(6, x), KUI_W - w - 6), py = LV_MIN(LV_MAX(6, y), KUI_H - h - 6);
    for (uint32_t i = 0; i < lv_obj_get_child_count(p); i++) lv_obj_set_width(lv_obj_get_child(p, (int32_t)i), w - 8);
    lv_obj_set_pos(p, px, py);
    kui_pop_open(p, NULL, ox, oy, .6f);
}

/* ---------- r3.2：基线摆放 ---------- */
bool kui_shoot_mode;
void kui_place_baseline(lv_obj_t *label, int x, int baseline_y)
{
    const lv_font_t *f = lv_obj_get_style_text_font(label, 0);
    lv_obj_set_pos(label, x, baseline_y - (f->line_height - f->base_line));
}
