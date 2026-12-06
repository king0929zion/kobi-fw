/* Kobi OS UI 公共头文件（真机与模拟器共用同一份 UI 代码） */
#pragma once
#include "lvgl.h"
#include <stdio.h>
void lv_image_cache_drop(const void *src);
#include "kobi_core.h"
#include "kobi_hal.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KUI_W 320
#define KUI_H 240

/* ---------------- 主题 token（来自原型 style.css） ---------------- */
typedef struct {
    bool dark;
    lv_color_t bg, sc_lowest, sc_low, sc, sc_high, sc_highest;
    lv_color_t on_surface, on_surface_var, outline, outline_var;
    lv_color_t primary, on_primary, primary_c, on_primary_c;
    lv_color_t secondary, on_secondary, secondary_c, on_secondary_c;
    lv_color_t tertiary, on_tertiary, tertiary_c, on_tertiary_c;
    lv_color_t apricot, apricot_c, on_apricot_c;
    lv_color_t rose, rose_c, on_rose_c;
    lv_color_t error, on_error, error_c, on_error_c;
    lv_color_t notif_bg;
    lv_color_t kobi_body, kobi_eye;   /* 浅色：墨色 #17203A + 纸色眼；深色：白身黑眼（暂定） */
    lv_color_t desk_bg, dd_a, dd_b, dd_c;
} kui_theme_t;
extern kui_theme_t T;
void kui_theme_apply(bool dark);

/* ---------------- 字体 ---------------- */
extern const lv_font_t kobi_font_r11, kobi_font_r12, kobi_font_r13, kobi_font_r16, kobi_font_r20;
extern const lv_font_t kobi_font_b12, kobi_font_b14, kobi_font_b16, kobi_font_b20;
extern const lv_font_t kobi_font_d22, kobi_font_d26, kobi_font_d38, kobi_font_d46, kobi_font_d62, kobi_font_l76;
#define F_BODY_S  (&kobi_font_r11)
#define F_BODY_M  (&kobi_font_r12)
#define F_BODY_L  (&kobi_font_r13)
#define F_LABEL   (&kobi_font_b12)
#define F_TITLE_M (&kobi_font_b14)
#define F_TITLE_L (&kobi_font_b16)

/* ---------------- 资源 ---------------- */
const uint8_t *kobi_icon_a8(const char *name, int size);
const uint8_t *kobi_wx_argb(const char *kind, int size, bool dark);

/* ---------------- 全局状态 ---------------- */
extern kobi_settings_t g_set;
void kui_settings_save(void);
uint32_t kui_ms(void);           /* 毫秒时钟（lv_tick） */
float kui_now(void);             /* 秒 */
float kui_rnd(float a, float b);

/* ---------------- 弹簧（与原型 springStep 相同的积分） ---------------- */
typedef struct { float x, v, t, k, z; } spring_t;
#define SPR_FAST   1400, .9f
#define SPR_DEF    700, .9f
#define SPR_SOFT   120, .95f
#define SPR_WANDER 38, 1.f
static inline spring_t spring_mk(float x, float k, float z) { spring_t s = {x, 0, x, k, z}; return s; }
void spring_step(spring_t *s, float dt);
bool spring_idle(const spring_t *s);

/* ---------------- 光栅化（抗锯齿多边形，覆盖率累积法） ---------------- */
typedef struct { int w, h; float *acc; } rz_t;
bool rz_init(rz_t *r, int w, int h);
void rz_free(rz_t *r);
void rz_line(rz_t *r, float x0, float y0, float x1, float y1);
void rz_poly(rz_t *r, const float *xy, int n);
/* 把累积的覆盖率以给定颜色/不透明度叠加到 ARGB8888 缓冲（stride=w），同时清空累积；更新 bbox[4]=x0,y0,x1,y1 */
void rz_fill_argb(rz_t *r, uint32_t *dst, lv_color_t c, float opa, int *bbox);
/* 生成 M3E 表现力形状轮廓（原型 m3Shape）：输出 96 点 */
int  m3_shape_points(const char *kind, float size, float *xy /* 2*96 */);
/* 生成 A8 形状遮罩图（缓存），用于应用图标底形和桌面点缀 */
const lv_image_dsc_t *m3_shape_img(const char *kind, int size);
/* Catmull-Rom 闭合曲线展平（原型 closedPath，tension=1/6） */
int  catmull_flatten(const float *pts, int n, float *out, int sub);

/* ---------------- 控件 ---------------- */
lv_obj_t *kui_obj(lv_obj_t *parent);                         /* 无样式透明容器 */
lv_obj_t *kui_label(lv_obj_t *parent, const char *txt, const lv_font_t *f, lv_color_t c);
lv_obj_t *kui_icon(lv_obj_t *parent, const char *name, int size, lv_color_t c);
void      kui_icon_set(lv_obj_t *img, const char *name, int size);
lv_obj_t *kui_wx_icon(lv_obj_t *parent, const char *kind, int size);
/* 圆形图标按钮（.ib）：按下时圆角变方（M3E 形变） */
typedef enum { IB_PLAIN, IB_TONAL, IB_FILLED, IB_SEL } ib_style_t;
lv_obj_t *kui_ibtn(lv_obj_t *parent, const char *icon, int icon_size, ib_style_t st, lv_event_cb_t cb, void *ud);
/* 药丸按钮（.btn） */
typedef enum { BTN_FILLED, BTN_TONAL, BTN_PTONAL, BTN_TEXT, BTN_OUTLINE, BTN_DANGER } btn_style_t;
lv_obj_t *kui_btn(lv_obj_t *parent, const char *icon, const char *txt, btn_style_t st, lv_event_cb_t cb, void *ud);
void      kui_btn_set_text(lv_obj_t *btn, const char *txt);
/* 顶部栏：返回 + 标题；返回 right 容器以便放按钮 */
lv_obj_t *kui_bar(lv_obj_t *page, const char *title, lv_obj_t **right);
/* M3E 开关 */
lv_obj_t *kui_switch(lv_obj_t *parent, bool on, lv_event_cb_t cb, void *ud);
/* M3E 滑块：粗轨道 + 竖条手柄 */
lv_obj_t *kui_slider(lv_obj_t *parent, int w, int v, const char *icon, lv_event_cb_t cb, void *ud);
int       kui_slider_get(lv_obj_t *s);
/* 列表行 */
lv_obj_t *kui_row(lv_obj_t *parent, const char *icon, const char *title, const char *value, bool chevron, lv_event_cb_t cb, void *ud);
lv_obj_t *kui_scroll_body(lv_obj_t *page, int top);
/* 吐司提示 */
void kui_toast(const char *txt);
void kui_menu(int x, int y, const char *const *labels, const char *const *icons, int n, int danger_idx, void (*cb)(int, void *), void *ud);
void kui_rel_time(time_t ts, char *out, size_t cap);
lv_obj_t *kui_fab(lv_obj_t *page, const char *icon, lv_event_cb_t cb, void *ud);
/* 确认弹窗 */
typedef void (*kui_confirm_cb_t)(bool yes, void *ud);
void kui_confirm(const char *title, const char *text, const char *yes, bool danger, kui_confirm_cb_t cb, void *ud);
/* 全屏键盘（输入文字后回调） */
typedef void (*kui_input_cb_t)(const char *text, void *ud);  /* text==NULL 表示取消 */
void kui_keyboard_open(const char *title, const char *init, bool password, kui_input_cb_t cb, void *ud);
bool kui_keyboard_is_open(void);

/* ---------------- Kobi 角色 ---------------- */
typedef struct kobi_s kobi_t;
kobi_t *kobi_create(lv_obj_t *parent, int size);
void    kobi_destroy(kobi_t *k);
void    kobi_set_pos(kobi_t *k, float x, float y, float s);
void    kobi_get_center(kobi_t *k, float *x, float *y);
float   kobi_radius(kobi_t *k);
void    kobi_set_running(kobi_t *k, bool on);
void    kobi_set_visible(kobi_t *k, bool on);
void    kobi_set_shape(kobi_t *k, int idx);
void    kobi_expr(kobi_t *k, const char *id, int hold_ms);  /* calm/happy/curious/... 或引擎 id */
void    kobi_set_base(kobi_t *k, const char *id);
void    kobi_look(kobi_t *k, float dx, float dy, int ms, float morph);
void    kobi_look_off(kobi_t *k, float morph);
void    kobi_blink(kobi_t *k);
void    kobi_dent(kobi_t *k, float angle, float depth);
void    kobi_emote(kobi_t *k, const char *kind, int hold_ms);
void    kobi_theme_changed(kobi_t *k);
/* 物理层直接访问（桌面行为用） */
typedef struct { spring_t *ox, *oy, *sx, *sy, *rot, *inflate; float *stretch_x, *stretch_y, *extra_rot, *breath_rate; } kobi_phys_t;
kobi_phys_t kobi_phys(kobi_t *k);
void kobi_press_expr(kobi_t *k, bool on);
bool kobi_near_eye(kobi_t *k, float lx, float ly, float r);
float kobi_unit_scale(kobi_t *k);   /* 每个引擎单位多少像素（含 s） */
void kobi_tick(kobi_t *k, float dt);
extern kobi_t *KOBI;   /* 桌面与 AI 共用的实例 */

/* ---------------- 导航 ---------------- */
typedef struct kui_page_def {
    const char *id;
    void (*create)(lv_obj_t *root, void *param);
    void (*destroy)(void);
    bool clear;          /* 透明页（AI 页，露出桌面背景与 Kobi） */
} kui_page_def_t;
typedef enum { VIA_SUB, VIA_FADE, VIA_APP, VIA_DESK } nav_via_t;
void nav_init(lv_obj_t *screen);
void nav_go(const kui_page_def_t *def, void *param, nav_via_t via);
void nav_go_from(const kui_page_def_t *def, void *param, const lv_area_t *from, lv_color_t tint);
void nav_back(void);
void nav_home(void);
void nav_rebuild(void);        /* 主题变化后重建当前页 */
const char *nav_top_id(void);
lv_obj_t *nav_layer(void);     /* 页面层 */
lv_obj_t *nav_overlay(void);   /* 覆盖层（弹窗/键盘） */
lv_obj_t *nav_kobi_layer(void);
void nav_set_icon_rect_fn(bool (*fn)(const char *app, lv_area_t *out, lv_color_t *tint));
void nav_desk_begin(const char *target);  /* 桌面手势 */
void nav_desk_drag(float p);
void nav_desk_release(float p, float vel);
bool nav_desk_active(void);
void nav_desk_back_drag(int phase, float dy, float vy);  /* 控制中心下拉返回 */

/* 页面定义 */
extern const kui_page_def_t PAGE_DESKTOP, PAGE_AI, PAGE_APPS, PAGE_CONTROL, PAGE_CLOCK, PAGE_WEATHER,
    PAGE_SETTINGS, PAGE_PERSONAL, PAGE_APPEARANCE, PAGE_AISVC, PAGE_NETWORK, PAGE_WIFI, PAGE_BT, PAGE_DISPLAY,
    PAGE_STORAGE, PAGE_ABOUT, PAGE_UPDATE, PAGE_PLACEHOLDER, PAGE_CITY, PAGE_TIMER, PAGE_POMO, PAGE_CALC,
    PAGE_TIMERSET, PAGE_POMOSET, PAGE_NOTES, PAGE_NOTE_EDIT, PAGE_CALENDAR, PAGE_EVENT_EDIT, PAGE_DRAW, PAGE_DRAW_GALLERY,
    PAGE_STORE, PAGE_STORE_DETAIL, PAGE_STORE_SEARCH, PAGE_STORE_APPS, PAGE_NOTIF, PAGE_MEMORY, PAGE_CHATS, PAGE_LTM, PAGE_DEFMODEL;

/* 桌面 / AI 相关 */
void desk_kobi_set_enabled(bool on);
void desk_apply(const char *target, float p);
void aik_enter(void);
void aik_leave(void);
/* 开机动画 */
void boot_start(void (*done)(void));
bool boot_running(void);

/* 入口 */
void kui_start(void);
const kui_page_def_t *kui_page_find(const char *id);
void kui_set_theme(bool dark);
void kui_screen_off(bool off);
void kui_user_activity(void);

/* 系统通知横幅 */
void kui_banner(const char *icon, const char *title, const char *text);

#ifdef __cplusplus
}
#endif
