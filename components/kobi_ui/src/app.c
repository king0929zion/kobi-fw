/* 系统入口：设置加载、主题、开机动画、熄屏/唤醒、通知横幅 */
#include "kui.h"
#include "kres.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "kobi_r3.h"
/* 21：设置只写变更项并批量提交（与上次保存的副本比较） */
static const kv_backend_t KV = {hal_kv_get_str, hal_kv_set_str_nc, hal_kv_get_i32, hal_kv_set_i32_nc, hal_kv_erase, hal_kv_commit, hal_kv_failures};
static kobi_settings_t s_saved;
#include "kapi.h"
extern kapi_ext_t g_ext;
static bool s_unsaved;
static uint32_t s_save_due;
static unsigned s_tries;
void kui_settings_committed(void) { s_saved=g_set; s_unsaved=false; s_tries=0; }
static void save_settings(bool retry)
{
    uint32_t before=kv_failures(&KV);
    if (s_unsaved) kobi_settings_save(&g_set,&KV); /* also repair partially written keys reverted by user */
    else kobi_settings_save_diff(&s_saved,&g_set,&KV);
    if (kv_failures(&KV)!=before) {
        if (!s_unsaved) kui_toast("设置未保存，将重试");
        s_unsaved=true;
        s_tries=retry?s_tries+1:0;
        s_save_due=lv_tick_get()+(2000u<<s_tries);
        if (s_tries==3) kui_toast("设置未保存，请检查存储");
        return;
    }
    kui_settings_committed();
    kapi_sync("device");
}
void kui_settings_save(void) { save_settings(false); }
const kv_backend_t *kui_kv(void) { return &KV; }

static lv_obj_t *s_off;          /* 熄屏黑幕 */
static bool s_screen_off;
static uint32_t s_last_act;
static bool s_boot;
static void (*s_boot_done)(void);

bool boot_running(void) { return s_boot; }
void kui_user_activity(void) { s_last_act = lv_tick_get(); }
uint32_t kui_last_act(void) { return s_last_act; }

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
    if (!lv_timer_create(boot_step, 200, NULL)) {
        s_boot = false;
        lv_obj_set_style_opa(s_off, LV_OPA_TRANSP, 0);
        kobi_set_visible(KOBI, true);
        desk_kobi_set_enabled(true);
        if (done) done();
    }
}

/* ---------------- r4.0 息屏时钟 ---------------- */
static lv_obj_t *s_aod;
bool kapi_dev_aod_on(void) { return s_aod != NULL; }
static void aod_draw(void)
{
    if (!s_aod) return;
    struct tm tm; hal_time_now(&tm); char b[16];
    int h = tm.tm_hour; if (g_ext.hour12) { h %= 12; if (!h) h = 12; }
    snprintf(b, sizeof b, g_ext.hour12 ? "%d:%02d" : "%02d:%02d", h, tm.tm_min);
    lv_label_set_text(s_aod, b);
    lv_obj_align(s_aod, LV_ALIGN_CENTER, (tm.tm_min % 5) * 6 - 12, (tm.tm_min % 3) * 8 - 8);   /* 每分钟轻微移位，防烧屏 */
}
static void aod_show(bool on)
{
    if (on && !s_aod) { s_aod = kui_label(s_off, "", &kobi_font_d46, lv_color_hex(0x8A8A96)); aod_draw(); hal_backlight_set(8); }
    else if (!on && s_aod) { lv_obj_delete(s_aod); s_aod = NULL; }
}
/* ---------------- 熄屏 / 唤醒 ---------------- */
bool kui_screen_is_off(void) { return s_screen_off; }
extern void kui_anim_visibility(bool screen_on);
void kui_screen_off(bool off)
{
    if (off == s_screen_off) return;
    s_screen_off = off;
    if (off) {
        if (!strcmp(nav_top_id(), "desktop")) kobi_set_base(KOBI, "closed");   /* 在桌面时先闭眼再熄屏 */
        lv_obj_set_style_opa(s_off, LV_OPA_COVER, 0);
        lv_obj_add_flag(s_off, LV_OBJ_FLAG_CLICKABLE);
        if (g_ext.aod) aod_show(true); else hal_backlight_set(0);   /* r4.0 息屏时钟：低亮度显示时间 */
        if (KOBI) kobi_set_running(KOBI, false);
        kui_anim_visibility(false);
    } else {
        aod_show(false);
        lv_obj_set_style_opa(s_off, LV_OPA_TRANSP, 0);
        lv_obj_remove_flag(s_off, LV_OBJ_FLAG_CLICKABLE);
        hal_backlight_set(g_set.brightness);
        if (KOBI) { kobi_set_running(KOBI, true); kobi_set_base(KOBI, KAPI_EXPR5[g_ext.expression]); }
        kui_user_activity();
        kui_anim_visibility(true);
    }
}
static void off_click(lv_event_t *e) { (void)e; kui_screen_off(false); }
static void idle_check(lv_timer_t *t)
{
    if (s_unsaved && s_tries<3 && (int32_t)(lv_tick_get()-s_save_due)>=0) save_settings(true);
    (void)t;
    extern bool tools_timer_running(void);
    if (s_screen_off) { aod_draw(); return; }
    if (s_boot) return;
    uint32_t idle = lv_tick_get() - s_last_act;
    extern bool r43_mood_tick(void), r43_power_handle(void);
    /* r4.0：桌面闲置 N 分钟 Kobi 打盹（不改变活跃度设定，只是换成困倦表情）；有操作恢复默认表情。r4.3：情绪开启时由情绪状态机接管 */
    static bool napping;
    if (!r43_mood_tick()) {
        bool nap = g_ext.sleep_idle_min && idle > (uint32_t)g_ext.sleep_idle_min * 60000u && !strcmp(nav_top_id(), "desktop");
        if (KOBI && nap != napping) { napping = nap; kobi_set_base(KOBI, nap ? "sleepy" : KAPI_EXPR5[g_ext.expression]); }
    } else napping = false;
    if (r43_power_handle()) return;   /* r4.3：暗屏 / 夜间模式开启时接管（两项都关 = r4.2 行为） */
    if (g_set.keep_on_timer && tools_timer_running()) return;   /* 计时常亮（可选） */
    if (kapi_night_now() && idle > 60000u) { kui_screen_off(true); return; }   /* r4.0 夜间休眠时段：闲置 1 分钟息屏 */
    if (!g_set.idle_off_s) return;
    if (idle > (uint32_t)g_set.idle_off_s * 1000u) kui_screen_off(true);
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

/* ---------------- 通知（r3）：勿扰策略、多横幅排队、点击进入对应事项 ---------------- */
static void y_cb(void *o, int32_t v) { lv_obj_set_y((lv_obj_t *)o, v); }
extern void notif_add2(const char *icon, const char *title, const char *text, const char *page, int param);
static nq_t s_nq; static lv_obj_t *s_bn; static nq_item_t s_bn_it;
static void banner_next(void);
static void banner_gone(lv_anim_t *a) { lv_obj_delete((lv_obj_t *)a->var); if (s_bn == a->var) s_bn = NULL; banner_next(); }
static void banner_click(lv_event_t *e)
{
    (void)e;
    if (!s_bn) return;
    const kui_page_def_t *pg = s_bn_it.page[0] ? kui_page_find(s_bn_it.page) : NULL;
    lv_anim_delete(s_bn, y_cb); lv_obj_delete(s_bn); s_bn = NULL;
    if (pg) nav_go(pg, (void *)(intptr_t)s_bn_it.param, VIA_SUB);
    banner_next();
}
static void banner_next(void)
{
    if (s_bn || !nq_pop(&s_nq, &s_bn_it)) return;
    lv_obj_t *b = s_bn = kui_obj(nav_overlay());
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, banner_click, LV_EVENT_CLICKED, NULL);
    lv_obj_set_size(b, 300, 52); lv_obj_set_x(b, 10);
    lv_obj_set_style_radius(b, 18, 0);
    lv_obj_set_style_bg_color(b, T.notif_bg, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_t *ic = kui_icon(b, s_bn_it.icon[0] ? s_bn_it.icon : "bell", 18, T.primary); lv_obj_set_pos(ic, 12, 17);
    lv_obj_t *t = kui_label(b, s_bn_it.title, &kobi_font_b12, T.on_surface); lv_obj_set_pos(t, 40, 8);
    lv_obj_t *x = kui_label(b, s_bn_it.text, F_BODY_S, T.on_surface_var); lv_obj_set_pos(x, 40, 27);
    lv_label_set_long_mode(x, LV_LABEL_LONG_DOT); lv_obj_set_width(x, 250);
    if (s_nq.n) { char m[8]; snprintf(m, sizeof m, "+%d", s_nq.n); lv_obj_t *c = kui_label(b, m, &kobi_font_b11, T.primary); lv_obj_align(c, LV_ALIGN_TOP_RIGHT, -10, 8); }
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, b); lv_anim_set_exec_cb(&a, y_cb);
    lv_anim_set_values(&a, -60, 8); lv_anim_set_duration(&a, 300); lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
    lv_anim_set_values(&a, 8, -60); lv_anim_set_delay(&a, 3000); lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
    lv_anim_set_completed_cb(&a, banner_gone);
    lv_anim_start(&a);
}
/* remind_way < 0：普通通知；>= 0：日程到点提醒，按 sched.remindWay 拆成表情、提示音两路（都在勿扰策略之后叠加，勿扰压掉的不会被打开） */
static void notify_core(int kind, const char *icon, const char *title, const char *text, const char *page, int param, int remind_way)
{
    bool dnd = kapi_dnd_now() || (g_ext.dnd_sched && !hal_time_source());
    np_t p = notif_policy(dnd, g_set.dnd_alarm, (nk_kind_t)kind, s_screen_off);
    bool face = false;
    if (remind_way >= 0) { face = kapi_remind_face(remind_way) && (p.wake || p.banner); p.sound = p.sound && kapi_remind_sound(remind_way); }
    if (p.list) notif_add2(icon, title, text, page, param);
    if (p.banner || p.wake) { extern void r43_mood_event(int ev); r43_mood_event(2); }   /* 勿扰只入列表 */
    if (p.wake && s_screen_off) kui_screen_off(false);
    if (p.banner) {
        nq_item_t it; memset(&it, 0, sizeof it);
        snprintf(it.icon, sizeof it.icon, "%s", icon ? icon : "bell"); snprintf(it.title, sizeof it.title, "%s", title ? title : "");
        snprintf(it.text, sizeof it.text, "%s", text ? text : ""); snprintf(it.page, sizeof it.page, "%s", page ? page : ""); it.param = param;
        nq_push(&s_nq, &it);
        banner_next();
    }
    if (p.sound) hal_beep();
    if (face) { extern void kapi_dev_remind_face(void); kapi_dev_remind_face(); }
}
void kui_notify(int kind, const char *icon, const char *title, const char *text, const char *page, int param) { notify_core(kind, icon, title, text, page, param, -1); }
void kui_remind(const char *icon, const char *title, const char *text, const char *page, int param) { notify_core(NK_CAL, icon, title, text, page, param, g_ext.remind_way); }
void kui_banner(const char *icon, const char *title, const char *text) { kui_notify(NK_INFO, icon, title, text, NULL, 0); }
#ifdef KOBI_SIM
bool kui_sim_has_banner(void) { return s_bn != NULL; }
#endif

/* ---------------- BOOT 长按进度（19）：满 2 秒翻转，松手取消 ---------------- */
static lv_obj_t *s_hold, *s_hold_bar;
void kui_boot_hold(float p)
{
    if (p < 0) { if (s_hold) { lv_obj_delete(s_hold); s_hold = NULL; kui_toast("已取消翻转"); } return; }
    if (!s_hold) {
        if (s_screen_off) kui_screen_off(false);
        s_hold = kui_obj(lv_layer_top()); lv_obj_set_size(s_hold, 240, 74); lv_obj_center(s_hold);
        lv_obj_set_style_radius(s_hold, 24, 0); lv_obj_set_style_bg_color(s_hold, T.sc_high, 0); lv_obj_set_style_bg_opa(s_hold, LV_OPA_COVER, 0);
        lv_obj_t *l = kui_label(s_hold, "继续按住翻转屏幕 · 松手取消", F_BODY_M, T.on_surface); lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 14);
        lv_obj_t *tr = kui_obj(s_hold); lv_obj_set_size(tr, 200, 8); lv_obj_align(tr, LV_ALIGN_BOTTOM_MID, 0, -16);
        lv_obj_set_style_radius(tr, 4, 0); lv_obj_set_style_bg_color(tr, T.sc_highest, 0); lv_obj_set_style_bg_opa(tr, LV_OPA_COVER, 0);
        s_hold_bar = kui_obj(tr); lv_obj_set_height(s_hold_bar, 8); lv_obj_set_style_radius(s_hold_bar, 4, 0);
        lv_obj_set_style_bg_color(s_hold_bar, T.primary, 0); lv_obj_set_style_bg_opa(s_hold_bar, LV_OPA_COVER, 0);
    }
    lv_obj_set_width(s_hold_bar, (int32_t)(LV_CLAMP(0.f, p, 1.f) * 200));
}

/* ---------------- 入口 ---------------- */
static void res_warn(lv_timer_t *t)
{
    (void)t;
    static const char *const L[] = {"确认"}; static const btn_style_t S[] = {BTN_PTONAL};
    lv_obj_t *d = kui_dialog("字库资源缺失或损坏", "请用电脑重新刷写资源分区。", L, S, 1, NULL, NULL);
    kui_dialog_show(d);
}
void kui_start(void)
{
    /* r4.2：最先装资源分区里的字库（之后创建的任何文字都要用到）；缺失 / 损坏时装内置降级字体，开机后提示 */
    { const uint8_t *rb = NULL; size_t rl = 0; hal_res_map(&rb, &rl); kres_load(rb, rl); }
    kobi_settings_load(&g_set, &KV);
    s_saved = g_set;
    hal_time_set_tz(g_set.tz);
    kui_ai_load();       /* 多服务商配置（/data/ai.json），同步默认服务商到 g_set */
    { extern void kvui_init(void); kvui_init(); }   /* r4 语音对话 */
    { extern void kapi_dev_init(void); kapi_dev_init(); }   /* r4.0 设备管理协议（App 对接） */
    kui_noshadow_install();
    /* r4.2 交互还原（docs/INTERACTION-PARITY-r4.2.md §3）：列表惯性按原型 enableDragScroll 每帧 ×0.93 衰减（LVGL 默认每 16 ms 减 10%）；
     * 长按时间按原型 onDrag 默认 480 ms（LVGL 默认 400 ms） */
    for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in))
        if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER) { lv_indev_set_scroll_throw(in, 7);
            lv_timer_t *reader = lv_indev_get_read_timer(in);
            if (reader) lv_timer_set_period(reader,8); lv_indev_set_long_press_time(in, 480); }
    kui_theme_apply(g_set.theme == 1);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_text_font(scr, F_BODY_M, 0);
    nav_init(scr);
    KOBI = kobi_create(nav_kobi_layer(), 136);
    if (!KOBI) {
        /* Avoid starting dependent services on a partially mounted desktop. */
        KOBI = kobi_create(nav_kobi_layer(), 104);
        if (!KOBI) return;
    }

    kobi_set_shape(KOBI, kobi_shape_for_setting(g_set.shape));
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
    kobi_set_base(KOBI, KAPI_EXPR5[g_ext.expression]);
    kui_user_activity();
    lv_timer_create(idle_check, 1000, NULL);
    extern void tools_service_start(void); extern void calendar_service_start(void);
    tools_service_start();      /* 计时器 / 番茄钟：开机即用 RTC 恢复 */
    calendar_service_start();   /* 日程提醒：开机即检查，不必先打开日历 */
    if (hal_data_readonly()) kui_notify(NK_SYS, "storage", "数据分区异常", "已停止写入以保护原有数据，可在 关于设备 处理", "about", 0);
    if (kres_status() != KRES_OK) { lv_timer_t *t = lv_timer_create(res_warn, 1200, NULL); if (t) lv_timer_set_repeat_count(t, 1); }
}
