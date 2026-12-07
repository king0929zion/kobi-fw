/* 天气（方案 A 排版型）：open-meteo 真实数据，手动选城市、记住城市、30 分钟缓存、无自动定位 */
#include "kui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>

static wx_data_t s_wx;
static time_t s_fetched;
static char s_wx_city[48];
static bool s_loading;
static char s_err[64];
static lv_obj_t *s_root, *s_body, *s_toast, *s_sheet;
static bool s_sheet_open;

static void build(void);
static time_t now_t(void) { struct tm tm; hal_time_now(&tm); return mktime(&tm); }

/* 磁盘缓存 /data/wx_cache.json：首行「时间戳 城市」，其后为 open-meteo 原始返回（存储页「清理临时缓存」会删除） */
static void cache_path(char *p, size_t c) { snprintf(p, c, "%s/wx_cache.json", hal_data_dir()); }
static void cache_write(const char *body)
{
    char p[96]; cache_path(p, sizeof p);
    FILE *f = fopen(p, "wb"); if (!f) return;
    fprintf(f, "%lld %s\n", (long long)now_t(), g_set.city); fputs(body, f); fclose(f);
}
static bool cache_read(void)
{
    char p[96]; cache_path(p, sizeof p);
    FILE *f = fopen(p, "rb"); if (!f) return false;
    long long ts = 0; char city[64] = "";
    if (fscanf(f, "%lld %63[^\n]\n", &ts, city) != 2 || strcmp(city, g_set.city) || !wx_cache_valid((time_t)ts, now_t())) { fclose(f); return false; }
    long st = ftell(f); fseek(f, 0, SEEK_END); long n = ftell(f) - st; fseek(f, st, SEEK_SET);
    bool ok = false;
    if (n > 0 && n < 256 * 1024) {
        char *b = (char *)malloc((size_t)n + 1);
        if (b) { size_t r = fread(b, 1, (size_t)n, f); b[r] = 0; wx_data_t w; if (wx_parse_forecast(b, &w)) { s_wx = w; s_fetched = (time_t)ts; snprintf(s_wx_city, sizeof s_wx_city, "%s", city); ok = true; } free(b); }
    }
    fclose(f);
    return ok;
}
void weather_cache_clear(void) { char p[96]; cache_path(p, sizeof p); remove(p); }
static void got(int status, const char *body, size_t len, void *ud)
{
    (void)len; (void)ud;
    s_loading = false;
    wx_data_t w;
    if (status == 200 && body && wx_parse_forecast(body, &w)) {
        s_wx = w; s_fetched = now_t(); s_err[0] = 0;
        cache_write(body);
        snprintf(s_wx_city, sizeof s_wx_city, "%s", g_set.city);
        if (s_toast) { struct tm tm; hal_time_now(&tm); char b[32]; snprintf(b, sizeof b, "已更新 %02d:%02d", tm.tm_hour, tm.tm_min); lv_label_set_text(s_toast, b); }
    } else {
        snprintf(s_err, sizeof s_err, status <= 0 ? "网络不可用" : "天气服务暂不可用（%d）", status);
        if (s_toast) lv_label_set_text(s_toast, "更新失败");
    }
    if (s_root) build();
}
static void fetch(bool force)
{
    if (s_loading) return;
    if (!force && s_fetched && wx_cache_valid(s_fetched, now_t()) && !strcmp(s_wx_city, g_set.city)) return;
    if (!force && cache_read()) return;
    s_loading = true;
    if (s_toast) lv_label_set_text(s_toast, "正在更新");
    char url[400];
    wx_build_forecast_url(url, sizeof url, g_set.city_lat, g_set.city_lon);
    hal_http_get_async(url, got, NULL);
}

static void refresh_cb(lv_event_t *e) { (void)e; fetch(true); }
static void city_cb(lv_event_t *e) { (void)e; nav_go(&PAGE_CITY, NULL, VIA_SUB); }
static void sheet_set(bool open)
{
    s_sheet_open = open;
    if (!s_sheet) return;
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, s_sheet);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_values(&a, lv_obj_get_y(s_sheet), open ? 240 - 190 : 240);
    lv_anim_set_duration(&a, 320);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}
static void more_cb(lv_event_t *e) { (void)e; sheet_set(!s_sheet_open); }
static lv_point_t s_p0;
static void swipe_ev(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
    if (c == LV_EVENT_PRESSED) s_p0 = p;
    else if (c == LV_EVENT_RELEASED) {
        int dy = p.y - s_p0.y, dx = p.x - s_p0.x;
        if (LV_ABS(dy) > 30 && LV_ABS(dy) > LV_ABS(dx)) sheet_set(dy < 0);
    }
}

static const char *WK[] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};

static void build(void)
{
    lv_obj_clean(s_body);
    s_sheet = NULL;
    if (!s_fetched) {
        lv_obj_t *l = kui_label(s_body, s_loading ? "正在获取天气…" : (s_err[0] ? s_err : "点右上角刷新获取天气"), F_BODY_M, T.on_surface_var);
        lv_obj_align(l, LV_ALIGN_CENTER, 0, -10);
        return;
    }
    const wx_data_t *w = &s_wx;
    wx_kind_t k = wx_kind(w->code, w->is_day);
    /* 主区 A：76px 细字温度（° 用主题色）+ 46px 图标 */
    char b[48];
    lv_obj_t *t = kui_label(s_body, "", &kobi_font_l76, T.on_surface);
    snprintf(b, sizeof b, "%d", (int)lroundf(w->temp)); lv_label_set_text(t, b);
    lv_obj_set_style_text_letter_space(t, -3, 0);
    lv_obj_set_pos(t, 20, 9);
    lv_obj_update_layout(t);
    int tw = lv_obj_get_width(t);
    lv_obj_t *deg = kui_obj(s_body);
    lv_obj_set_size(deg, 11, 11); lv_obj_set_pos(deg, 20 + tw + 2, 25);
    lv_obj_set_style_radius(deg, 6, 0); lv_obj_set_style_border_width(deg, 3, 0); lv_obj_set_style_border_color(deg, T.primary, 0);
    lv_obj_t *ic = kui_wx_icon(s_body, wx_icon_name(k), 46);
    lv_obj_set_pos(ic, 20 + tw + 24, 31);
    lv_obj_t *sub = kui_obj(s_body);
    lv_obj_set_pos(sub, 23, 85); lv_obj_set_size(sub, 280, 20);
    lv_obj_set_flex_flow(sub, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sub, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(sub, 8, 0);
    kui_label(sub, wx_text(w->code), &kobi_font_b12, T.on_surface);
    lv_obj_t *sep = kui_obj(sub); lv_obj_set_size(sep, 3, 3); lv_obj_set_style_radius(sep, 2, 0);
    lv_obj_set_style_bg_color(sep, T.outline_var, 0); lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
    snprintf(b, sizeof b, "最高 %d°  最低 %d°", (int)lroundf(w->today_max), (int)lroundf(w->today_min));
    kui_label(sub, b, F_BODY_M, T.on_surface_var);
    /* 逐小时：纯文字三行 */
    lv_obj_t *hr = lv_obj_create(s_body);
    lv_obj_remove_style_all(hr);
    lv_obj_set_pos(hr, 0, 120); lv_obj_set_size(hr, 320, 68);
    lv_obj_set_style_pad_hor(hr, 10, 0);
    lv_obj_set_flex_flow(hr, LV_FLEX_FLOW_ROW);
    lv_obj_set_scroll_dir(hr, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(hr, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_snap_x(hr, LV_SCROLL_SNAP_START);
    for (int i = 0; i < w->n_hours; i++) {
        const wx_hour_t *h = &w->hours[i];
        lv_obj_t *c = kui_obj(hr);
        lv_obj_set_size(c, 52, 68);
        lv_obj_add_flag(c, LV_OBJ_FLAG_SNAPPABLE);
        bool now = i == 0;
        snprintf(b, sizeof b, "%02d:00", h->hour);
        lv_obj_t *l1 = kui_label(c, now ? "现在" : b, now ? &kobi_font_b12 : F_BODY_M, now ? T.primary : T.on_surface_var);
        lv_obj_align(l1, LV_ALIGN_TOP_MID, 0, 1);
        lv_obj_t *wi = kui_wx_icon(c, wx_icon_name(wx_kind(h->code, h->is_day)), 24);
        lv_obj_align(wi, LV_ALIGN_TOP_MID, 0, 20);
        snprintf(b, sizeof b, "%d°", (int)lroundf(h->temp));
        lv_obj_t *l3 = kui_label(c, b, now ? &kobi_font_b16 : &kobi_font_r16, now ? T.primary : T.on_surface);
        lv_obj_align(l3, LV_ALIGN_TOP_MID, 0, 45);
    }
    /* 上箭头：展开 3 天 */
    lv_obj_t *more = kui_obj(s_body);
    lv_obj_add_flag(more, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(more, 48, 22); lv_obj_set_pos(more, 136, 200 - 20);
    lv_obj_t *mi = kui_icon(more, "chevu", 16, T.on_surface_var);
    lv_obj_set_style_image_opa(mi, 140, 0);
    lv_obj_center(mi);
    lv_obj_add_event_cb(more, more_cb, LV_EVENT_CLICKED, NULL);
    /* 3 天面板 */
    s_sheet = kui_obj(s_root);
    lv_obj_add_flag(s_sheet, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s_sheet, 320, 190 + 28);
    lv_obj_set_pos(s_sheet, 0, s_sheet_open ? 50 : 240);
    lv_obj_set_style_bg_color(s_sheet, T.dark ? T.sc : T.sc_low, 0); lv_obj_set_style_bg_opa(s_sheet, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_sheet, 28, 0);
    lv_obj_add_event_cb(s_sheet, more_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *g = kui_obj(s_sheet); lv_obj_set_size(g, 32, 4); lv_obj_set_style_radius(g, 2, 0);
    lv_obj_set_style_bg_color(g, T.outline_var, 0); lv_obj_set_style_bg_opa(g, LV_OPA_COVER, 0);
    lv_obj_align(g, LV_ALIGN_TOP_MID, 0, 9);
    float lo = 999, hi = -999;
    for (int i = 0; i < w->n_days; i++) { if (w->days[i].tmin < lo) lo = w->days[i].tmin; if (w->days[i].tmax > hi) hi = w->days[i].tmax; }
    if (hi - lo < 1) hi = lo + 1;
    for (int i = 0; i < w->n_days; i++) {
        const wx_day_t *d = &w->days[i];
        int y = 22 + i * 40;
        lv_obj_t *dn = kui_label(s_sheet, i == 0 ? "今天" : WK[d->wday], &kobi_font_b12, T.on_surface);
        lv_obj_set_pos(dn, 22, y + 12);
        lv_obj_t *di = kui_wx_icon(s_sheet, wx_icon_name(wx_kind(d->code, true)), 20);
        lv_obj_set_pos(di, 22 + 46, y + 10);
        snprintf(b, sizeof b, "%d°", (int)lroundf(d->tmin));
        lv_obj_t *l = kui_label(s_sheet, b, &kobi_font_r13, T.on_surface_var);
        lv_obj_set_width(l, 30); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_pos(l, 22 + 80, y + 11);
        int bx = 22 + 120, bw = 320 - 22 - 40 - bx;
        lv_obj_t *bar = kui_obj(s_sheet);
        lv_obj_set_pos(bar, bx, y + 17); lv_obj_set_size(bar, bw, 6);
        lv_obj_set_style_radius(bar, 3, 0);
        lv_obj_set_style_bg_color(bar, T.on_surface, 0); lv_obj_set_style_bg_opa(bar, 20, 0);
        lv_obj_t *fill = kui_obj(bar);
        int x0 = (int)((d->tmin - lo) / (hi - lo) * bw), x1 = (int)((d->tmax - lo) / (hi - lo) * bw);
        lv_obj_set_pos(fill, x0, 0); lv_obj_set_size(fill, LV_MAX(6, x1 - x0), 6);
        lv_obj_set_style_radius(fill, 3, 0);
        lv_obj_set_style_bg_color(fill, lv_color_hex(0x86A8EA), 0);
        lv_obj_set_style_bg_grad_color(fill, lv_color_hex(0xEE9A6B), 0);
        lv_obj_set_style_bg_grad_dir(fill, LV_GRAD_DIR_HOR, 0);
        lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
        if (i == 0) {
            lv_obj_t *dot = kui_obj(s_sheet);
            int cx = bx + (int)((w->temp - lo) / (hi - lo) * bw);
            lv_obj_set_size(dot, 10, 10); lv_obj_set_pos(dot, cx - 5, y + 15);
            lv_obj_set_style_radius(dot, 5, 0); lv_obj_set_style_bg_color(dot, T.on_surface, 0); lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(dot, 2, 0); lv_obj_set_style_border_color(dot, T.dark ? T.sc : T.sc_low, 0);
        }
        snprintf(b, sizeof b, "%d°", (int)lroundf(d->tmax));
        lv_obj_t *h2 = kui_label(s_sheet, b, &kobi_font_b12, T.on_surface);
        lv_obj_set_pos(h2, 320 - 22 - 30, y + 12);
    }
    struct tm tm; time_t ft = s_fetched; localtime_r(&ft, &tm);
    snprintf(b, sizeof b, "Open-Meteo · 更新于 %02d:%02d", tm.tm_hour, tm.tm_min);
    lv_obj_t *ft_l = kui_label(s_sheet, b, &kobi_font_r11, T.on_surface_var);
    lv_obj_set_style_text_opa(ft_l, 166, 0);
    lv_obj_align(ft_l, LV_ALIGN_TOP_RIGHT, -22, 22 + 3 * 40 + 4);
    /* 第 5 节：未来降雨窗口 + 板载室内温湿度（与室外分列） */
    int pr[24], hh[24], n = 0, a, z, mx; bool known = false;
    for (int i = 0; i < w->n_hours && n < 24; i++) { pr[n] = w->hours[i].prob < 0 ? 0 : w->hours[i].prob; hh[n] = w->hours[i].hour; known |= w->hours[i].prob >= 0; n++; }
    if (known) {
        if (wx_rain_window(pr, hh, n, 40, &a, &z, &mx)) snprintf(b, sizeof b, "%02d:00–%02d:00 可能下雨（最高 %d%%）", a, z, mx);
        else snprintf(b, sizeof b, "未来 24 小时没有明显降雨");
    } else snprintf(b, sizeof b, "降雨概率暂缺");
    lv_obj_t *rw = kui_obj(s_sheet); lv_obj_set_pos(rw, 22, 22 + 3 * 40 + 24); lv_obj_set_size(rw, 276, 20);
    lv_obj_set_flex_flow(rw, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(rw, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER); lv_obj_set_style_pad_column(rw, 6, 0);
    kui_icon(rw, "drop", 16, T.primary); kui_label(rw, b, F_BODY_S, T.on_surface);
    float it, ih;
    if (hal_env_read(&it, &ih)) {
        lv_obj_t *in = kui_obj(s_sheet); lv_obj_set_pos(in, 22, 22 + 3 * 40 + 46); lv_obj_set_size(in, 276, 20);
        lv_obj_set_flex_flow(in, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(in, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER); lv_obj_set_style_pad_column(in, 6, 0);
        kui_icon(in, "storage", 16, T.tertiary);
        snprintf(b, sizeof b, "室内 %.1f° · 湿度 %.0f%%（板载传感器）", it, ih); kui_label(in, b, F_BODY_S, T.on_surface);
    }
}

static void create(lv_obj_t *root, void *param)
{
    (void)param;
    s_root = root;
    s_sheet_open = false;
    /* 顶栏：返回 · 城市名（纯文字 + 小箭头）· 刷新 */
    lv_obj_t *bar = kui_obj(root);
    lv_obj_set_size(bar, 320, 40);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(bar, 4, 0);
    extern void nav_back_cb(lv_event_t *e);
    kui_ibtn(bar, "back", 22, IB_PLAIN, nav_back_cb, NULL);
    lv_obj_t *cb = kui_obj(bar);
    lv_obj_add_flag(cb, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(cb, LV_SIZE_CONTENT, 36);
    lv_obj_set_style_radius(cb, 18, 0);
    lv_obj_set_style_bg_color(cb, T.on_surface, LV_STATE_PRESSED); lv_obj_set_style_bg_opa(cb, 26, LV_STATE_PRESSED);
    lv_obj_set_style_pad_left(cb, 6, 0); lv_obj_set_style_pad_right(cb, 8, 0);
    lv_obj_set_flex_flow(cb, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(cb, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(cb, 3, 0);
    kui_label(cb, g_set.city, &kobi_font_b16, T.on_surface);
    kui_icon(cb, "chevd", 16, T.on_surface_var);
    lv_obj_add_event_cb(cb, city_cb, LV_EVENT_CLICKED, NULL);
    s_toast = kui_label(bar, "", &kobi_font_r11, T.on_surface_var);
    lv_obj_set_flex_grow(s_toast, 1);
    lv_obj_set_style_text_align(s_toast, LV_TEXT_ALIGN_RIGHT, 0);
    kui_ibtn(bar, "refresh", 22, IB_PLAIN, refresh_cb, NULL);
    s_body = kui_obj(root);
    lv_obj_set_pos(s_body, 0, 40); lv_obj_set_size(s_body, 320, 200);
    lv_obj_add_flag(s_body, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_body, swipe_ev, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_body, swipe_ev, LV_EVENT_RELEASED, NULL);
    build();
    fetch(false);
}
static void destroy(void) { s_root = s_body = s_toast = s_sheet = NULL; }
const kui_page_def_t PAGE_WEATHER = {"weather", create, destroy, false};

/* 模拟器 / 测试注入数据 */
void weather_inject(const wx_data_t *w, time_t at) { s_wx = *w; s_fetched = at; snprintf(s_wx_city, sizeof s_wx_city, "%s", g_set.city); }

/* ======================= 城市选择 ======================= */
static const struct { const char *n; float la, lo; } CITIES[] = {
    {"北京", 39.9042f, 116.4074f}, {"上海", 31.2222f, 121.4581f}, {"广州", 23.1291f, 113.2644f}, {"深圳", 22.5431f, 114.0579f},
    {"杭州", 30.2741f, 120.1551f}, {"成都", 30.5728f, 104.0668f}, {"武汉", 30.5928f, 114.3055f}, {"西安", 34.3416f, 108.9398f},
    {"南京", 32.0603f, 118.7969f}, {"重庆", 29.5630f, 106.5516f}, {"东京", 35.6762f, 139.6503f}, {"伦敦", 51.5072f, -.1276f}, {"纽约", 40.7128f, -74.0060f},
};
static lv_obj_t *s_list;
static wx_place_t s_res[8]; static int s_nres;
static void pick(const char *n, float la, float lo)
{
    snprintf(g_set.city, sizeof g_set.city, "%s", n);
    g_set.city_lat = la; g_set.city_lon = lo;
    kui_settings_save();
    s_fetched = 0;
    nav_back();
}
static void preset_cb(lv_event_t *e) { int i = (int)(intptr_t)lv_event_get_user_data(e); pick(CITIES[i].n, CITIES[i].la, CITIES[i].lo); }
static void res_cb(lv_event_t *e) { int i = (int)(intptr_t)lv_event_get_user_data(e); pick(s_res[i].name, s_res[i].lat, s_res[i].lon); }
static void show_list(void)
{
    lv_obj_clean(s_list);
    if (s_nres > 0) {
        for (int i = 0; i < s_nres; i++) {
            char v[100]; snprintf(v, sizeof v, "%s %s", s_res[i].admin, s_res[i].country);
            kui_row(s_list, "loc", s_res[i].name, v, false, res_cb, (void *)(intptr_t)i);
        }
        return;
    }
    lv_obj_t *s = kui_label(s_list, "常用城市", &kobi_font_b12, T.primary);
    lv_obj_set_style_pad_left(s, 10, 0);
    for (unsigned i = 0; i < sizeof CITIES / sizeof CITIES[0]; i++)
        kui_row(s_list, "loc", CITIES[i].n, !strcmp(CITIES[i].n, g_set.city) ? "当前" : NULL, false, preset_cb, (void *)(intptr_t)i);
}
static void geo_got(int status, const char *body, size_t len, void *ud)
{
    (void)len; (void)ud;
    if (!s_list) return;
    if (status != 200) { kui_toast("搜索失败，请检查网络"); return; }
    s_nres = wx_parse_geocode(body, s_res, 8);
    if (s_nres <= 0) { s_nres = 0; kui_toast("没有找到这个城市"); }
    show_list();
}
static void search_done(const char *text, void *ud)
{
    (void)ud;
    if (!text || !*text) return;
    char url[300]; wx_build_geocode_url(url, sizeof url, text);
    hal_http_get_async(url, geo_got, NULL);
}
static void search_cb(lv_event_t *e) { (void)e; kui_keyboard_open("搜索城市", "", false, search_done, NULL); }
static void city_create(lv_obj_t *root, void *param)
{
    (void)param;
    lv_obj_t *right;
    kui_bar(root, "选择城市", &right);
    kui_ibtn(right, "search", 20, IB_PLAIN, search_cb, NULL);
    s_nres = 0;
    s_list = kui_scroll_body(root, 40);
    show_list();
}
static void city_destroy(void) { s_list = NULL; }
const kui_page_def_t PAGE_CITY = {"city", city_create, city_destroy, false};
