/* Kobi OS UI 公共头文件（真机与模拟器共用同一份 UI 代码） */
#pragma once
#include "lvgl.h"
#include <stdio.h>
void lv_image_cache_drop(const void *src);
#include "kobi_core.h"
#include "kobi_hal.h"
#include "kobi_r3.h"
#include "kapi.h"
extern kapi_ext_t g_ext;      /* r4.0 新增设置（kapi_dev.c） */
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
    lv_color_t kobi_body, kobi_eye;   /* 浅色：墨色 #17203A + 纸色眼；深色：白身黑眼（2026-12-11 皇上定稿） */
    lv_color_t desk_bg, dd_a, dd_b, dd_c;
} kui_theme_t;
extern kui_theme_t T;
void kui_theme_apply(bool dark);

/* ---------------- 字体 ---------------- */
extern const lv_font_t kobi_font_r11, kobi_font_r12, kobi_font_r13, kobi_font_r16, kobi_font_r20;
extern const lv_font_t kobi_font_b12, kobi_font_b14, kobi_font_b16, kobi_font_b20;
extern const lv_font_t kobi_font_b10, kobi_font_b11, kobi_font_b13, kobi_font_r26, kobi_font_r28, kobi_font_d42, kobi_font_d24;
extern const lv_font_t kobi_font_d22, kobi_font_d26, kobi_font_d38, kobi_font_d46, kobi_font_d62, kobi_font_l76;
extern const lv_font_t kobi_font_b15, kobi_font_r15, kobi_font_d14, kobi_font_d32, kobi_font_w22b, kobi_font_d20, kobi_font_d18, kobi_font_b20d, kobi_font_b17d;
/* r3.2：按基线摆放文字（原型量尺给的是 CSS 基线位置；LVGL 标签顶 = 基线 − (line_height − base_line)） */
void kui_place_baseline(lv_obj_t *label, int x, int baseline_y);
/* r3.2：截图对照模式（等同原型 ?shoot=1：冻结装饰性循环动画，如时钟冒号呼吸）。只由模拟器/测试打开，真机为 false */
extern bool kui_shoot_mode;
#define F_BODY_S  (&kobi_font_r11)
#define F_BODY_M  (&kobi_font_r12)
#define F_BODY_L  (&kobi_font_r13)
/* r4.0 display.fontSize：正文字号随设置（便签编辑正文、AI 回复 → kui_font_body；用户气泡 → kui_font_bubble）。m 档与 r3 相同 */
const lv_font_t *kui_font_px(int px);
#define kui_font_body()   kui_font_px(kapi_font_px(g_ext.font_size, KAPI_FONT_BODY))
#define kui_font_bubble() kui_font_px(kapi_font_px(g_ext.font_size, KAPI_FONT_BUBBLE))
#define F_LABEL   (&kobi_font_b12)
#define F_TITLE_M (&kobi_font_b14)
#define F_TITLE_L (&kobi_font_b16)

/* ---------------- 资源 ---------------- */
const uint8_t *kobi_icon_a8(const char *name, int size);
const uint8_t *kobi_wx_argb(const char *kind, int size, bool dark);

/* ---------------- 全局状态 ---------------- */
extern kobi_settings_t g_set;
void kui_settings_save(void);
void kui_settings_committed(void);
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
/* r4.3.1：累积缓冲改为 Q16 定点整数（ESP32-C5 是 rv32imac，没有 FPU，逐像素浮点全是软件模拟）；
 * 只扫描本轮写到的行列范围（ux0..ux1 × uy0..uy1），不再整块画布逐像素扫。几何（每条边每行几次）仍用浮点。 */
typedef struct { int w, h; int32_t *acc; int ux0, ux1, uy0, uy1; } rz_t;
bool rz_init(rz_t *r, int w, int h);
void rz_free(rz_t *r);
void rz_line(rz_t *r, float x0, float y0, float x1, float y1);
void rz_poly(rz_t *r, const float *xy, int n);
/* 把累积的覆盖率以给定颜色/不透明度叠加到 ARGB8888 缓冲（stride=w），同时清空累积；更新 bbox[4]=x0,y0,x1,y1 */
void rz_fill_argb(rz_t *r, uint32_t *dst, lv_color_t c, float opa, int *bbox);
/* 生成 M3E 表现力形状轮廓（原型 m3Shape）：输出 96 点 */
/* Bounded Q16 scratch. r->h is the strip height, dst is w by height. */
#define KOBI_RASTER_ROWS 32
void rz_paint(rz_t *r, uint32_t *dst, int height, const float *xy, int n,
              lv_color_t color, float opacity, int *bbox);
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

/* ---------------- r2 新增 ---------------- */
typedef struct kui_page_def kui_page_def_t;
#define KUI_FLAG_MODAL LV_OBJ_FLAG_USER_1      /* 菜单/弹窗/键盘：nav_home 时统一关闭 */
void kui_keyboard_close(void);                 /* 取消并关闭（不回调） */
typedef enum { KB_TEXT, KB_PASSWORD, KB_URL, KB_KEY } kb_mode_t;
void kui_keyboard_open_ex(const char *title, const char *init, kb_mode_t mode, int max, kui_input_cb_t cb, void *ud);
void kui_noshadow_install(void);
int  kui_shadow_audit(char *log, size_t cap, int *nobj);
void kui_overlays_close(void);
void kui_pop_open(lv_obj_t *panel, lv_obj_t *scrim, int ox, int oy, float s0);
int32_t kui_spring_value(int kind, int32_t t_ms);   /* kind 0 fast 1 def 2 slow；返回 0..1024 */
uint16_t kui_spring_dur(int kind);
int32_t kui_spring_path_def(const lv_anim_t *a);
int32_t kui_spring_path_fast(const lv_anim_t *a);
const lv_style_transition_dsc_t *kui_tr_fast(void);
lv_obj_t *kui_sec(lv_obj_t *parent, const char *t);
lv_obj_t *kui_list(lv_obj_t *parent);
void kui_list_done(lv_obj_t *list);
void kui_list_round(lv_obj_t *parent, int from, int to);
lv_obj_t *kui_chip(lv_obj_t *parent, const char *txt, bool on, lv_event_cb_t cb, void *ud);
lv_obj_t *kui_field(lv_obj_t *parent, const char *label, const char *value, bool placeholder, const char *action, lv_event_cb_t cb, void *ud, lv_event_cb_t act_cb);
void kui_ccol(char c, lv_color_t *bg, lv_color_t *fg);
lv_obj_t *kui_bcard(lv_obj_t *parent, const char *icon, const char *name, char c, const kui_page_def_t *pg, int x, int y, int w, int h, bool row);
void kui_bento(lv_obj_t *root, const char *const *icons, const char *const *names, const char *cols_c, const kui_page_def_t *const *pgs, int n, int cols, int rows, bool row, int fixed_h, bool center);
void kui_tap_point(int *x, int *y);
lv_obj_t *kui_seg(lv_obj_t *parent, const char *const *labels, const char *const *icons, int n, int sel, int h, void (*cb)(int));
/* 通用对话框：返回遮罩对象，lv_obj_get_user_data(遮罩) 为自定义内容容器；填好内容后调用 kui_dialog_show 弹出。cb(idx) 点外部为 -1 */
lv_obj_t *kui_dialog(const char *title, const char *text, const char *const *labels, const btn_style_t *styles, int n, void (*cb)(int, void *), void *ud);
void kui_dialog_show(lv_obj_t *scrim);
extern const kui_page_def_t PAGE_MODELS, PAGE_VOICESVC, PAGE_STT, PAGE_TTS;
/* AI 配置与聊天记录（page_aicfg.c） */
extern ai_cfg_t g_ai;
void kui_ai_load(void);
void kui_ai_save(void);
bool kui_ai_cfg(hal_ai_cfg_t *out);           /* 默认服务商；未配置返回 false */
bool kui_label_safe_text(lv_obj_t *label, const char *txt);   /* 字库没有的字显示为 □ */
extern chatlog_t g_chats;
void kui_chats_load(void);
void kui_chats_save(void);
bool kui_chat_sess_save(cl_session_t *s);
bool kui_chat_sess_load(cl_session_t *s);

/* ---------------- Kobi 角色 ---------------- */
typedef struct kobi_s kobi_t;
kobi_t *kobi_create(lv_obj_t *parent, int size);
kobi_t *kobi_create_static(lv_obj_t *parent, int size, int shape, float cx, float cy);
void    kobi_destroy(kobi_t *k);
void    kobi_cached(kobi_t *k, bool on);
void    kobi_set_pos(kobi_t *k, float x, float y, float s);
void    kobi_get_center(kobi_t *k, float *x, float *y);
float   kobi_radius(kobi_t *k);
void    kobi_set_running(kobi_t *k, bool on);
void    kobi_set_visible(kobi_t *k, bool on);
/* Stable settings/API indices 0..5 map to the actual 6 skin shapes in UI order. */
int     kobi_shape_for_setting(int setting);
void    kobi_set_shape(kobi_t *k, int idx);
/* r3 角色装饰：-2 跟随设置（默认），-1 无，0..8 固定；所有 Kobi 渲染时读取设置，桌面 / AI / 时钟 / 番茄钟同步 */
void    kobi_set_deco(kobi_t *k, int idx);
int     kobi_deco_current(kobi_t *k);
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
struct kui_page_def {
    const char *id;
    void (*create)(lv_obj_t *root, void *param);
    void (*destroy)(void);
    bool clear;          /* 透明页（AI 页，露出桌面背景与 Kobi） */
};
typedef enum { VIA_SUB, VIA_FADE, VIA_APP, VIA_DESK } nav_via_t;
void nav_init(lv_obj_t *screen);
void nav_go(const kui_page_def_t *def, void *param, nav_via_t via);
/* Non-disruptive App navigation: no duplicate, rebuild, stack reset, or interrupted gesture. */
bool nav_try_go_public(const kui_page_def_t *def);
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
void nav_desk_cancel(void);                  /* r4.1：手势取消（PRESS_LOST）→ 弹回，不提交 */
bool nav_desk_active(void);
void nav_desk_back_drag(int phase, float dy, float vy);  /* 控制中心下拉返回 */
/* r4.2 交互还原（docs/INTERACTION-PARITY-r4.2.md） */
#define NAV_VEL_STALE_MS 90                         /* 松手前这么久没移动 → 速度按 0（原型 onDrag） */
void nav_vel_update(float *vx, float *vy, lv_point_t *last, uint32_t *tl, lv_point_t pt, uint32_t now);   /* px/ms，EMA .7/.3 */
bool nav_desk_grab_armed(void);                     /* 桌面转场动画中：覆盖层接手层是否在 */
void nav_sheet_drag(const kui_page_def_t *def, int phase, float dy, float vy);   /* 通知中心跟手：0 开始 1 移动 2 松手 3 取消 */
void nav_sheet_close(void);
bool nav_sheet_active(void);
float nav_desk_p(void);                              /* 桌面转场进度（无转场 -1），轨迹测试用 */
float nav_sheet_p(void);
void *nav_anim(float from, float to, float vel, float k, float z, void (*apply)(float, void *), void (*done)(void *), void *ud);
bool nav_transition_active(void);
void nav_anim_stop(void *h);

/* 页面定义 */
extern const kui_page_def_t PAGE_DESKTOP, PAGE_AI, PAGE_APPS, PAGE_CONTROL, PAGE_CLOCK, PAGE_WEATHER,
    PAGE_SETTINGS, PAGE_PERSONAL, PAGE_APPEARANCE, PAGE_AISVC, PAGE_NETWORK, PAGE_WIFI, PAGE_BT, PAGE_DISPLAY,
    PAGE_STORAGE, PAGE_ABOUT, PAGE_UPDATE, PAGE_PLACEHOLDER, PAGE_CITY, PAGE_TIMER, PAGE_POMO, PAGE_CALC, PAGE_MAZE, PAGE_GAME2048,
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
/* r3：带类型（nk_kind_t，决定勿扰下是否响铃 / 亮屏）和点击目标（页面 id + 参数）的通知 */
void kui_notify(int kind, const char *icon, const char *title, const char *text, const char *page, int param);
/* r4.0：日程到点提醒（按 sched.remindWay 决定 Kobi 表情 / 提示音） */
void kui_remind(const char *icon, const char *title, const char *text, const char *page, int param);
bool kui_screen_is_off(void);
void kui_boot_hold(float progress);
const kv_backend_t *kui_kv(void);
/* r3：原子写的便捷封装（<数据目录>/name） */
bool kui_save_file(const char *name, const char *data);
char *kui_load_file(const char *name, size_t max, bool *corrupt);   /* 主档坏了自动读 .bak；corrupt=两份都不可用 */
void kui_data_path(char *out, size_t cap, const char *name);
/* r3：演示数据（仅在用户打开「演示数据」时加载） */
bool kui_demo_on(void);
/* r3 新页面 */
extern const kui_page_def_t PAGE_VOICECHAT, PAGE_AI_ADV, PAGE_CLOCKSETTINGS;
extern const kui_page_def_t PAGE_ENV;         /* r4.2 温湿度 */
extern const kui_page_def_t PAGE_SPPROV;      /* r4.2 语音供应商（param = KP_ASR / KP_TTS） */
void env_page_refresh(void);
extern const kui_page_def_t PAGE_ALARMS;      /* r4.0 闹钟 */
extern const kui_page_def_t PAGE_SELFTEST, PAGE_BACKUP, PAGE_PROVISION, PAGE_WEBMGR, PAGE_VMEMO, PAGE_DIAG, PAGE_ADVANCED, PAGE_WIFI_SAVED, PAGE_DECO;
extern const kui_page_def_t PAGE_PERSONA_CALL, PAGE_POWER;   /* r4.3 人设与称呼、息屏与夜间 */
/* r3：跨页数据接口（网页管理 / 语音备忘 / 备份恢复后重载） */
char *notes_export_json(void);
bool  notes_import_json(const char *json, int *count);
int   notes_add_text(const char *title, const char *text);
void  notes_reload(void);
void  calendar_reload(void);
void  calendar_new_with_title(const char *title);
char *draw_export_json(void);
void  draw_reload(void);
void  chats_reload(void);
void  ltm_reload(void);

#ifdef __cplusplus
}
#endif
