/* 系统入口：设置加载、主题、开机动画、熄屏/唤醒、通知横幅 */
#include "kui.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static const kv_backend_t KV = {hal_kv_get_str, hal_kv_set_str, hal_kv_get_i32, hal_kv_set_i32};
void kui_settings_save(void) { kobi_settings_save(&g_set, &KV); }

static lv_obj_t *s_off;          /* 熄屏黑幕 */
static bool s_screen_off;
static uint32_t s_last_act;
static bool s_boot;
static void (*s_boot_done)(void);

bool boot_running(void) { return s_boot; }
void kui_user_activity(void) { s_last_act = lv_tick_get(); }

/* ---------------- 开机动画约 1.6 秒：亮起 → 闭眼出现 → 睁眼 → 舒展 → 桌面 ---------------- */
typedef struct { int step; } boot_t;
static void boot_step(lv_timer_t *t)
{
    static int step;
    kobi_phys_t p = kobi_phys(KOBI);
    switch (step++) {
    case 0: /* 闭眼出现 */
        kobi_set_visible(KOBI, true);
        kobi_set_base(KOBI, "closed");
        p.inflate->x = .55f; p.inflate->t = 1;
        lv_obj_set_style_opa(s_off, LV_OPA_TRANSP, 0);
        lv_timer_set_period(t, 600);
        break;
    case 1: /* 睁眼 */
        kobi_set_base(KOBI, "calm");
        lv_timer_set_period(t, 380);
        break;
    case 2: /* 舒展 */
        p.sy->v += 1.6f; p.sx->v -= .8f;
        kobi_expr(KOBI, "happy", 500);
        lv_timer_set_period(t, 620);
        break;
    default:
        lv_timer_delete(t);
        step = 0;
        s_boot = false;
        desk_kobi_set_enabled(true);
        if (s_boot_done) s_boot_done();
        break;
    }
}
void boot_start(void (*done)(void))
{
    s_boot = true; s_boot_done = done;
    desk_kobi_set_enabled(false);
    lv_obj_set_style_opa(s_off, LV_OPA_COVER, 0);
    kobi_set_visible(KOBI, false);
    lv_timer_create(boot_step, 200, NULL);
}

/* ---------------- 熄屏 / 唤醒 ---------------- */
void kui_screen_off(bool off)
{
    if (off == s_screen_off) return;
    s_screen_off = off;
    if (off) {
        if (!strcmp(nav_top_id(), "desktop")) kobi_set_base(KOBI, "closed");   /* 在桌面时先闭眼再熄屏 */
        lv_obj_set_style_opa(s_off, LV_OPA_COVER, 0);
        lv_obj_add_flag(s_off, LV_OBJ_FLAG_CLICKABLE);
        hal_backlight_set(0);
        if (KOBI) kobi_set_running(KOBI, false);
    } else {
        lv_obj_set_style_opa(s_off, LV_OPA_TRANSP, 0);
        lv_obj_remove_flag(s_off, LV_OBJ_FLAG_CLICKABLE);
        hal_backlight_set(g_set.brightness);
        if (KOBI) { kobi_set_running(KOBI, true); kobi_set_base(KOBI, "calm"); }
        kui_user_activity();
    }
}
static void off_click(lv_event_t *e) { (void)e; kui_screen_off(false); }
static void idle_check(lv_timer_t *t)
{
    (void)t;
    if (s_screen_off || s_boot || !g_set.idle_off_s) return;
    if (lv_tick_get() - s_last_act > (uint32_t)g_set.idle_off_s * 1000u) kui_screen_off(true);
}
static void any_input(lv_event_t *e) { (void)e; kui_user_activity(); }

/* ---------------- 主题 ---------------- */
void kui_set_theme(bool dark)
{
    g_set.theme = dark ? 1 : 0;
    kui_settings_save();
    kui_theme_apply(dark);
    lv_obj_set_style_bg_color(lv_screen_active(), T.bg, 0);
    nav_rebuild();
    if (KOBI) kobi_theme_changed(KOBI);
}

/* ---------------- 通知横幅（3 秒后收起） ---------------- */
static void banner_del(lv_anim_t *a) { lv_obj_delete((lv_obj_t *)a->var); }
static void y_cb(void *o, int32_t v) { lv_obj_set_y((lv_obj_t *)o, v); }
extern void notif_add(const char *icon, const char *title, const char *text);
void kui_banner(const char *icon, const char *title, const char *text)
{
    notif_add(icon, title, text);
    lv_obj_t *b = kui_obj(nav_overlay());
    lv_obj_set_size(b, 300, 52); lv_obj_set_x(b, 10);
    lv_obj_set_style_radius(b, 18, 0);
    lv_obj_set_style_bg_color(b, T.notif_bg, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_t *ic = kui_icon(b, icon ? icon : "bell", 18, T.primary); lv_obj_set_pos(ic, 12, 17);
    lv_obj_t *t = kui_label(b, title, &kobi_font_b12, T.on_surface); lv_obj_set_pos(t, 40, 8);
    lv_obj_t *x = kui_label(b, text, F_BODY_S, T.on_surface_var); lv_obj_set_pos(x, 40, 27);
    lv_label_set_long_mode(x, LV_LABEL_LONG_DOT); lv_obj_set_width(x, 250);
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, b); lv_anim_set_exec_cb(&a, y_cb);
    lv_anim_set_values(&a, -60, 8); lv_anim_set_duration(&a, 300); lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
    lv_anim_set_values(&a, 8, -60); lv_anim_set_delay(&a, 3000); lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
    lv_anim_set_completed_cb(&a, banner_del);
    lv_anim_start(&a);
    if (!g_set.dnd) hal_beep();
    if (s_screen_off) { kui_screen_off(false); }
}

/* ---------------- 入口 ---------------- */
void kui_start(void)
{
    kobi_settings_load(&g_set, &KV);
    kui_ai_load();       /* 多服务商配置（/data/ai.json），同步默认服务商到 g_set */
    kui_noshadow_install();
    kui_theme_apply(g_set.theme == 1);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_text_font(scr, F_BODY_M, 0);
    nav_init(scr);
    KOBI = kobi_create(nav_kobi_layer(), 136);
    static const int SKIN_IDX[] = {0, 1, 6, 2, 3, 7};
    kobi_set_shape(KOBI, SKIN_IDX[g_set.shape]);
    kobi_set_pos(KOBI, 160, 118, 1);
    s_off = kui_obj(lv_layer_top());
    lv_obj_set_size(s_off, KUI_W, KUI_H);
    lv_obj_set_style_bg_color(s_off, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_off, LV_OPA_COVER, 0);
    lv_obj_set_style_opa(s_off, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(s_off, off_click, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(scr, any_input, LV_EVENT_PRESSED, NULL);
    hal_backlight_set(g_set.brightness);
    hal_volume_set(g_set.volume);
    nav_go(&PAGE_DESKTOP, NULL, VIA_SUB);
    kui_user_activity();
    lv_timer_create(idle_check, 1000, NULL);
}
