/* 应用中心（4×2 每页，横滑翻页，分页指示器）+ 控制中心（原型 pages-main.js） */
#include "kui.h"
#include <string.h>
#include <stdio.h>
#include <math.h>

typedef struct { const char *id, *name, *icon, *shape; char c; const kui_page_def_t *page; } app_t;
static const app_t APPS[] = {
    {"clock", "时钟", "clock", "cookie9", 'p', &PAGE_CLOCK},
    {"weather", "天气", "sun", "sunny", 'a', &PAGE_WEATHER},
    {"notes", "便签", "note", "squircle", 't', &PAGE_NOTES},
    {"timer", "计时器", "timer", "clover", 's', &PAGE_TIMER},
    {"calendar", "日历", "cal", "arch", 'r', &PAGE_CALENDAR},
    {"calc", "计算器", "calc", "pill", 'n', &PAGE_CALC},
    {"pomo", "番茄钟", "tomato", "flower", 'a', &PAGE_POMO},
    {"draw", "画板", "palette", "cookie12", 't', &PAGE_DRAW},
    {"store", "Kobi Store", "bag", "gem", 'p', &PAGE_STORE},
    {"vmemo", "语音备忘", "mic", "cookie9", 's', &PAGE_VMEMO},
    {"env", "温湿度", "drop", "cookie12", 's', &PAGE_ENV},   /* r4.2：新应用补在末尾（apps_order.txt 已有补尾逻辑，旧顺序不乱） */
    {"maze", "重力迷宫", "maze", "cookie9", 't', &PAGE_MAZE},
    {"game2048", "2048", "apps", "squircle", 'a', &PAGE_GAME2048},
};
#define NAPPS (int)(sizeof APPS / sizeof APPS[0])

static void colors(char c, lv_color_t *bg, lv_color_t *fg)
{
    switch (c) {
    case 'p': *bg = T.primary_c; *fg = T.on_primary_c; break;
    case 's': *bg = T.secondary_c; *fg = T.on_secondary_c; break;
    case 't': *bg = T.tertiary_c; *fg = T.on_tertiary_c; break;
    case 'a': *bg = T.apricot_c; *fg = T.on_apricot_c; break;
    case 'r': *bg = T.rose_c; *fg = T.on_rose_c; break;
    default: *bg = T.sc_highest; *fg = T.on_surface; break;
    }
}

static lv_obj_t *s_track, *s_dots, *s_shp[NAPPS], *s_item[NAPPS];
/* 排序：s_ord[槽位] = APPS 下标；长按弹菜单，长按后拖动 = 调整位置；保存在 数据目录/apps_order.txt */
static int s_ord[NAPPS];
static bool s_ord_ok;
static int s_drag_i = -1;          /* 正在拖动的应用（APPS 下标） */
static bool s_drag_moved;
static lv_point_t s_dp0; static int32_t s_dx0, s_dy0;
static void build_items(void);
static int s_page;
static float s_off;
static lv_timer_t *s_anim;
static spring_t s_sp;
static lv_point_t s_p0; static float s_base; static bool s_dragging; static float s_vx; static lv_point_t s_lastp; static uint32_t s_lt;

static int npages(void) { return (NAPPS + 7) / 8; }
static void set_off(float v) { s_off = v; if (s_track) lv_obj_set_style_translate_x(s_track, (int32_t)v, 0); }
static void draw_dots(void)
{
    if (!s_dots) return;
    lv_obj_clean(s_dots);
    for (int i = 0; i < npages(); i++) {
        lv_obj_t *d = kui_obj(s_dots);
        lv_obj_set_size(d, i == s_page ? 16 : 6, 6);
        lv_obj_set_style_radius(d, 3, 0);
        lv_obj_set_style_bg_color(d, i == s_page ? T.primary : T.outline_var, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    }
}
static void anim_tick(lv_timer_t *t)
{
    (void)t;
    spring_step(&s_sp, .016f);
    set_off(s_sp.x);
    if (spring_idle(&s_sp)) { set_off(s_sp.t); lv_timer_delete(s_anim); s_anim = NULL; }
}
static void to_page(int p, float vel)
{
    s_page = LV_CLAMP(0, p, npages() - 1);
    s_sp = spring_mk(s_off, 520, .92f); s_sp.t = -s_page * 320.f; s_sp.v = vel;
    if (!s_anim) s_anim = lv_timer_create(anim_tick, 16, NULL);
    draw_dots();
}

static void ord_default(void) { for (int i = 0; i < NAPPS; i++) s_ord[i] = i; }
static void ord_save(void)
{
    char p[96]; snprintf(p, sizeof p, "%s/apps_order.txt", hal_data_dir());
    FILE *f = fopen(p, "w"); if (!f) return;
    for (int k = 0; k < NAPPS; k++) fprintf(f, "%s\n", APPS[s_ord[k]].id);
    fclose(f);
}
static void ord_load(void)
{
    if (s_ord_ok) return;
    s_ord_ok = true; ord_default();
    char p[96]; snprintf(p, sizeof p, "%s/apps_order.txt", hal_data_dir());
    FILE *f = fopen(p, "r"); if (!f) return;
    int n = 0; bool used[NAPPS] = {0}; char ln[32];
    while (n < NAPPS && fgets(ln, sizeof ln, f)) {
        ln[strcspn(ln, "\r\n")] = 0;
        for (int i = 0; i < NAPPS; i++) if (!used[i] && !strcmp(APPS[i].id, ln)) { s_ord[n++] = i; used[i] = true; break; }
    }
    fclose(f);
    for (int i = 0; i < NAPPS; i++) if (!used[i]) s_ord[n++] = i;   /* 新增应用补到末尾 */
}
static int slot_of(int app) { for (int k = 0; k < NAPPS; k++) if (s_ord[k] == app) return k; return 0; }
static void slot_xy(int k, int32_t *x, int32_t *y) { *x = (k / 8) * 320 + 6 + (k % 4) * 77; *y = 4 + (k % 8 / 4) * 88; }
static void ord_move(int app, int to)
{
    int from = slot_of(app);
    to = LV_CLAMP(0, to, NAPPS - 1);
    if (from == to) return;
    if (from < to) memmove(&s_ord[from], &s_ord[from + 1], (to - from) * sizeof(int));
    else memmove(&s_ord[to + 1], &s_ord[to], (from - to) * sizeof(int));
    s_ord[to] = app;
    ord_save();
}

static const app_t *s_open_app;
static bool icon_rect(const char *app_id, lv_area_t *out, lv_color_t *tint)
{
    for (int i = 0; i < NAPPS; i++) {
        const app_t *a = &APPS[i];
        const char *pid = a->page ? a->page->id : "placeholder";
        if (strcmp(pid, app_id) != 0 && !(s_open_app == a && !strcmp(app_id, "placeholder"))) continue;
        if (!s_shp[i] || slot_of(i) / 8 != s_page) return false;
        lv_obj_update_layout(s_shp[i]);
        lv_obj_get_coords(s_shp[i], out);
        lv_color_t fg; colors(a->c, tint, &fg);
        return true;
    }
    return false;
}

static void track_ev(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
    uint32_t now = lv_tick_get();
    if (s_drag_i >= 0) return;   /* 正在拖动图标时不翻页 */
    if (c == LV_EVENT_PRESSED) {
        s_p0 = p; s_base = s_off; s_dragging = false; s_vx = 0; s_lastp = p; s_lt = now;
        if (s_anim) { lv_timer_delete(s_anim); s_anim = NULL; }
    } else if (c == LV_EVENT_PRESSING) {
        int dx = p.x - s_p0.x;
        if (!s_dragging && LV_ABS(dx) >= 7) s_dragging = true;   /* 原型 onDrag slop 7 */
        { float vy_ = 0; nav_vel_update(&s_vx, &vy_, &s_lastp, &s_lt, p, now); }   /* r4.2：原型 onDrag 速度估计 */
        if (s_dragging) set_off(LV_CLAMP(-(npages() - 1) * 320.f - 40, s_base + dx, 40.f));
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        if (lv_tick_get() - s_lt > NAV_VEL_STALE_MS) s_vx = 0;
        if (s_dragging) { int target = (int)lroundf(-(s_off + s_vx * 180) / 320.f); to_page(target, s_vx * 1000); }
        else if (s_off != -s_page * 320.f) to_page(s_page, 0);
    }
}

static void open_cb(lv_event_t *e)
{
    if (s_dragging || s_drag_i >= 0) return;
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    const app_t *a = &APPS[i];
    s_open_app = a;
    lv_area_t r; lv_obj_get_coords(s_shp[i], &r);
    lv_color_t bg, fg; colors(a->c, &bg, &fg);
    nav_go_from(a->page ? a->page : &PAGE_PLACEHOLDER, (void *)a->name, &r, bg);
}

static void rebuild_async(void *ud) { (void)ud; build_items(); }
static int s_menu_app;
static void menu_pick(int k, void *ud)
{
    (void)ud;
    int i = s_menu_app;
    if (k == 0) {
        const app_t *a = &APPS[i]; s_open_app = a;
        lv_area_t r; lv_obj_get_coords(s_shp[i], &r);
        lv_color_t bg, fg; colors(a->c, &bg, &fg);
        nav_go_from(a->page ? a->page : &PAGE_PLACEHOLDER, (void *)a->name, &r, bg);
    } else if (k == 1) { ord_move(i, 0); s_page = 0; set_off(0); build_items(); draw_dots(); kui_toast("已移到最前"); }
    else if (k == 2) { ord_default(); ord_save(); build_items(); kui_toast("已恢复默认排序"); }
}
static void item_ev(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    lv_obj_t *it = s_item[i];
    lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
    if (c == LV_EVENT_LONG_PRESSED) {
        if (s_dragging) return;               /* 正在翻页，不进入拖动 */
        s_drag_i = i; s_drag_moved = false; s_dp0 = p;
        s_dx0 = lv_obj_get_x(it); s_dy0 = lv_obj_get_y(it);
        lv_obj_move_foreground(it);
        lv_obj_set_style_transform_scale(s_shp[i], 282, 0);
        lv_obj_set_style_opa(it, 230, 0);
    } else if (c == LV_EVENT_PRESSING && s_drag_i == i) {
        int dx = p.x - s_dp0.x, dy = p.y - s_dp0.y;
        if (!s_drag_moved && (LV_ABS(dx) > 6 || LV_ABS(dy) > 6)) s_drag_moved = true;
        if (s_drag_moved) lv_obj_set_pos(it, s_dx0 + dx, s_dy0 + dy);
    } else if ((c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) && s_drag_i == i) {
        s_drag_i = -1;
        lv_obj_set_style_transform_scale(s_shp[i], 256, 0);
        lv_obj_set_style_opa(it, LV_OPA_COVER, 0);
        if (!s_drag_moved) {
            /* 长按不动：弹出菜单 */
            s_menu_app = i;
            static const char *l[] = {"打开", "移到最前", "恢复默认排序"}, *ic[] = {"apps", "up", "restart"};
            lv_area_t r; lv_obj_get_coords(it, &r);
            kui_menu(LV_CLAMP(8, r.x1, 160), LV_CLAMP(40, r.y1 + 40, 120), l, ic, 3, -1, menu_pick, NULL);
            return;
        }
        /* 拖动松手：按图标中心落在的格子重新排序 */
        int32_t cx = lv_obj_get_x(it) + 38, cy = lv_obj_get_y(it) + 40;
        int col = LV_CLAMP(0, (cx - s_page * 320 - 6) / 77, 3), row = LV_CLAMP(0, (cy - 4) / 88, 1);
        ord_move(i, s_page * 8 + row * 4 + col);
        lv_async_call(rebuild_async, NULL);   /* 不能在自身事件里删除对象 */
    }
}
static lv_obj_t *maze_icon(lv_obj_t *parent, lv_color_t color)
{
    static const uint8_t segments[][4] = {
        {1,1,20,3}, {1,1,3,20}, {18,1,3,15}, {1,18,20,3},
        {7,4,3,10}, {7,12,8,3}, {13,7,3,5}, {12,5,4,4},
    };
    lv_obj_t *icon = kui_obj(parent);
    lv_obj_set_size(icon, 22, 22);
    for (unsigned i = 0; i < sizeof segments / sizeof segments[0]; ++i) {
        const uint8_t *s = segments[i];
        lv_obj_t *line = kui_obj(icon);
        lv_obj_set_pos(line, s[0], s[1]);
        lv_obj_set_size(line, s[2], s[3]);
        lv_obj_set_style_radius(line, 2, 0);
        lv_obj_set_style_bg_color(line, color, 0);
        lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    }
    return icon;
}
static lv_obj_t *tiles_icon(lv_obj_t *parent, lv_color_t color)
{
    lv_obj_t *icon = kui_obj(parent);
    lv_obj_set_size(icon, 22, 22);
    for (int i = 0; i < 4; ++i) {
        lv_obj_t *tile = kui_obj(icon);
        lv_obj_set_pos(tile, 1 + (i % 2) * 11, 1 + (i / 2) * 11);
        lv_obj_set_size(tile, 9, 9);
        lv_obj_set_style_radius(tile, 2, 0);
        lv_obj_set_style_bg_color(tile, color, 0);
        lv_obj_set_style_bg_opa(tile, i == 0 ? 115 : LV_OPA_COVER, 0);
    }
    return icon;
}
static void build_items(void)
{
    if (!s_track) return;
    lv_obj_clean(s_track);
    memset(s_shp, 0, sizeof s_shp); memset(s_item, 0, sizeof s_item);
    for (int k = 0; k < NAPPS; k++) {
        int i = s_ord[k];
        const app_t *a = &APPS[i];
        int32_t x, y; slot_xy(k, &x, &y);
        lv_obj_t *it = kui_obj(s_track);
        s_item[i] = it;
        lv_obj_set_pos(it, x, y);
        lv_obj_set_size(it, 77, 80);
        lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_set_flex_flow(it, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(it, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_top(it, 4, 0);
        lv_obj_set_style_pad_row(it, 4, 0);
        lv_obj_t *shp = kui_obj(it);
        lv_obj_set_size(shp, 46, 46);
        lv_obj_set_style_transform_pivot_x(shp, 23, 0); lv_obj_set_style_transform_pivot_y(shp, 23, 0);
        lv_obj_set_style_transform_scale(shp, 230, LV_STATE_PRESSED);
        lv_color_t bg, fg; colors(a->c, &bg, &fg);
        lv_obj_t *bgs = lv_image_create(shp);
        lv_image_set_src(bgs, m3_shape_img(a->shape, 46));
        lv_obj_set_style_image_recolor(bgs, bg, 0); lv_obj_set_style_image_recolor_opa(bgs, LV_OPA_COVER, 0);
        lv_obj_t *ic = a->page == &PAGE_MAZE ? maze_icon(shp, fg) :
                       a->page == &PAGE_GAME2048 ? tiles_icon(shp, fg) : kui_icon(shp, a->icon, 22, fg);
        lv_obj_center(ic);
        s_shp[i] = shp;
        lv_obj_t *nm = kui_label(it, a->name, &kobi_font_r11, T.on_surface);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        lv_obj_set_style_max_width(nm, 72, 0);
        lv_obj_add_event_cb(it, open_cb, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(it, item_ev, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(it, item_ev, LV_EVENT_PRESSING, (void *)(intptr_t)i);
        lv_obj_add_event_cb(it, item_ev, LV_EVENT_RELEASED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(it, item_ev, LV_EVENT_PRESS_LOST, (void *)(intptr_t)i);
    }
}

static void apps_create(lv_obj_t *root, void *param)
{
    (void)param;
    lv_obj_t *bar = kui_bar(root, "", NULL);
    (void)bar;
    s_track = kui_obj(root);
    lv_obj_set_pos(s_track, 0, 36);
    lv_obj_set_size(s_track, 320 * npages(), 182);
    lv_obj_add_flag(s_track, LV_OBJ_FLAG_CLICKABLE);
    ord_load(); s_drag_i = -1;
    build_items();
    lv_obj_add_event_cb(s_track, track_ev, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_track, track_ev, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_track, track_ev, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_track, track_ev, LV_EVENT_PRESS_LOST, NULL);
    s_dots = kui_obj(root);
    lv_obj_set_size(s_dots, KUI_W, 6);
    lv_obj_align(s_dots, LV_ALIGN_BOTTOM_MID, 0, -12);
    lv_obj_set_flex_flow(s_dots, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_dots, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_dots, 5, 0);
    s_page = LV_CLAMP(0, s_page, npages() - 1);
    set_off(-s_page * 320.f);
    draw_dots();
    nav_set_icon_rect_fn(icon_rect);
}
static void apps_destroy(void)
{
    if (s_anim) { lv_timer_delete(s_anim); s_anim = NULL; }
    s_track = s_dots = NULL; s_drag_i = -1;
    memset(s_shp, 0, sizeof s_shp); memset(s_item, 0, sizeof s_item);
}
const kui_page_def_t PAGE_APPS = {"apps", apps_create, apps_destroy, false};

/* ======================= 控制中心 ======================= */
static lv_obj_t *s_tiles;
static void draw_tiles(void);
static void tile_cb(lv_event_t *e)
{
    const char *k = (const char *)lv_event_get_user_data(e);
    if (!strcmp(k, "settings")) { nav_go(&PAGE_SETTINGS, NULL, VIA_SUB); return; }
    if (!strcmp(k, "theme")) { kui_set_theme(!g_set.theme); return; }
    if (!strcmp(k, "wifi")) { g_set.wifi_on = !g_set.wifi_on; hal_wifi_enable(g_set.wifi_on); }
    else if (!strcmp(k, "bt")) { g_set.bt_on = !g_set.bt_on; hal_ble_enable(g_set.bt_on); }
    else if (!strcmp(k, "dnd")) g_set.dnd = !g_set.dnd;
    kui_settings_save();
    draw_tiles();
}
static void tile(const char *k, const char *icon, const char *label, bool on, int span)
{
    lv_obj_t *b = kui_obj(s_tiles);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(b, span == 2 ? 195 : ((lv_obj_get_child_count(s_tiles) - 1) % 3 == 2 ? 94 : 95), 46);   /* r3.2：原型 94.7/195.3 */
    lv_obj_set_style_radius(b, on ? 14 : 23, 0);
    lv_obj_set_style_radius(b, 10, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(b, on ? T.primary : T.sc_high, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(b, 13, 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, 8, 0);
    lv_color_t fg = on ? T.on_primary : T.on_surface;
    kui_icon(b, icon, 20, fg);
    kui_label(b, label, &kobi_font_b12, fg);
    lv_obj_add_event_cb(b, tile_cb, LV_EVENT_CLICKED, (void *)k);
}
static void draw_tiles(void)
{
    if (!s_tiles) return;
    lv_obj_clean(s_tiles);
    tile("wifi", g_set.wifi_on ? "wifi" : "wifioff", "Wi-Fi", g_set.wifi_on, 1);
    tile("bt", "bt", "蓝牙", g_set.bt_on, 1);
    tile("dnd", "dnd", "勿扰", g_set.dnd, 1);
    tile("theme", g_set.theme ? "moon" : "sun", g_set.theme ? "深色" : "浅色", g_set.theme, 1);
    tile("settings", "gear", "设置", false, 2);
}
static void bright_cb(lv_event_t *e)
{
    lv_obj_t *s = lv_event_get_target(e);
    int v = kui_slider_get(s);
    g_set.brightness = v < 8 ? 8 : v;
    hal_backlight_set(g_set.brightness);
    if (lv_event_get_code(e) == LV_EVENT_READY) kui_settings_save();
}
static void vol_cb(lv_event_t *e)
{
    lv_obj_t *s = lv_event_get_target(e);
    g_set.volume = kui_slider_get(s);
    hal_volume_set(g_set.volume);
    if (lv_event_get_code(e) == LV_EVENT_READY) { kui_settings_save(); hal_beep(); }
}
static float s_gy0;
static void grip_ev(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
    if (c == LV_EVENT_PRESSED) { s_gy0 = p.y; nav_desk_back_drag(0, 0, 0); }
    else if (c == LV_EVENT_PRESSING) nav_desk_back_drag(1, LV_MAX(0, p.y - s_gy0), 0);
    else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        float dy = p.y - s_gy0;
        nav_desk_back_drag(2, dy, dy < 6 ? 1.f : (dy > 60 ? .5f : 0.f));
    }
}
static void ctl_back(lv_event_t *e) { (void)e; nav_back(); }
static void ctl_create(lv_obj_t *root, void *param)
{
    (void)param;
    lv_obj_t *bar = kui_obj(root);
    lv_obj_set_size(bar, KUI_W, 40);
    kui_ibtn(bar, "back", 22, IB_PLAIN, ctl_back, NULL);
    lv_obj_set_pos(lv_obj_get_child(bar, 0), 4, 2);
    lv_obj_t *grip = kui_obj(bar);
    lv_obj_add_flag(grip, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(grip, 44, 2); lv_obj_set_size(grip, 320 - 48, 36);
    lv_obj_t *gi = kui_obj(grip);
    lv_obj_set_size(gi, 32, 4); lv_obj_set_style_radius(gi, 2, 0);
    lv_obj_set_style_bg_color(gi, T.outline_var, 0); lv_obj_set_style_bg_opa(gi, LV_OPA_COVER, 0);
    lv_obj_align(gi, LV_ALIGN_CENTER, -18, 0);
    lv_obj_add_event_cb(grip, grip_ev, LV_EVENT_ALL, NULL);
    lv_obj_t *sl = kui_obj(root);
    lv_obj_set_pos(sl, 12, 40); lv_obj_set_size(sl, 296, 76);
    lv_obj_set_flex_flow(sl, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(sl, 4, 0);
    kui_slider(sl, 296, g_set.brightness, "bright", bright_cb, NULL);
    kui_slider(sl, 296, g_set.volume, "vol", vol_cb, NULL);
    s_tiles = kui_obj(root);
    lv_obj_set_size(s_tiles, 296, 98);
    lv_obj_set_pos(s_tiles, 12, 240 - 12 - 98);
    lv_obj_set_flex_flow(s_tiles, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(s_tiles, 6, 0);
    lv_obj_set_style_pad_row(s_tiles, 6, 0);
    draw_tiles();
}
static void ctl_destroy(void) { s_tiles = NULL; }
const kui_page_def_t PAGE_CONTROL = {"control", ctl_create, ctl_destroy, false};

/* ======================= 占位页（下一轮移植 / 无法真实实现） ======================= */
static void ph_create(lv_obj_t *root, void *param)
{
    const char *name = param ? (const char *)param : "应用";
    kui_bar(root, name, NULL);
    lv_obj_t *c = kui_obj(root);
    lv_obj_set_size(c, 260, LV_SIZE_CONTENT);
    lv_obj_align(c, LV_ALIGN_CENTER, 0, 14);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(c, 8, 0);
    kui_icon(c, "apps", 24, T.on_surface_var);
    bool store = !strcmp(name, "Kobi Store");
    lv_obj_t *l = kui_label(c, store ? "商店下载需要服务器端支持，固件中保留为占位" : "该应用将在下一轮移植到固件", F_BODY_M, T.on_surface_var);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, 240);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
}
const kui_page_def_t PAGE_PLACEHOLDER = {"placeholder", ph_create, NULL, false};
