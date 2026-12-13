/* 天气（方案 A 排版型）：open-meteo 真实数据，手动选城市、记住城市、30 分钟缓存、无自动定位 */
#include "kui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>

static wx_data_t s_wx;
static time_t s_fetched;
typedef struct { char city[48]; float lat,lon; } location_t;
static location_t s_location;
static location_t current_city(void)
{
    location_t loc = {.lat=g_set.city_lat, .lon=g_set.city_lon};
    snprintf(loc.city,sizeof loc.city,"%s",g_set.city);
    return loc;
}
static bool matches(const location_t *loc)
{
    return loc->lat==g_set.city_lat && loc->lon==g_set.city_lon &&
           !strncmp(loc->city,g_set.city,sizeof loc->city);
}
static bool s_loading, s_drag;
static lv_obj_t *s_hours;
static char s_err[64];
static lv_obj_t *s_root, *s_body, *s_toast, *s_sheet;
static bool s_sheet_open;
static lv_timer_t *s_toast_t;
static void toast_clear(lv_timer_t *t) { (void)t; s_toast_t = NULL; if (s_toast) lv_label_set_text(s_toast, ""); }
static void toast_say(const char *txt, int ms)
{
    if (!s_toast) return;
    lv_label_set_text(s_toast, txt);
    if (s_toast_t) { lv_timer_delete(s_toast_t); s_toast_t = NULL; }
    if (ms) { s_toast_t = lv_timer_create(toast_clear, ms, NULL); if (s_toast_t) lv_timer_set_repeat_count(s_toast_t, 1); }
}

static void build(void);

/* A native gradient avoids a full RGB565 surface and 76800 square roots. */
static void tint_update(wx_kind_t k)
{
    lv_color_t c; int pct;
    switch (k) {
    case WX_SUN: c = T.apricot_c; pct = 48; break;
    case WX_PART: c = lv_color_mix(T.apricot_c, T.secondary_c, 128); pct = 34; break;
    case WX_CLOUD: case WX_FOG: c = T.sc_highest; pct = 55; break;
    case WX_RAIN: case WX_THUNDER: case WX_SNOW: c = T.secondary_c; pct = 34; break;
    default: c = T.primary_c; pct = 34; break;   /* night */
    }
    lv_obj_set_style_bg_color(s_root,lv_color_mix(c,T.bg,pct*3/2),0);
    lv_obj_set_style_bg_grad_color(s_root,T.bg,0);
    lv_obj_set_style_bg_grad_stop(s_root,166,0);
    lv_obj_set_style_bg_grad_dir(s_root,LV_GRAD_DIR_VER,0);
}
static time_t now_t(void) { struct tm tm; hal_time_now(&tm); return mktime(&tm); }

/* Keep the existing cache path for storage accounting and reset. Versioned
 * disposable data, never a user document. Older JSON caches remain readable. */
typedef struct {
    uint32_t tag;
    location_t loc;
    int64_t at;
    wx_data_t wx;
    uint32_t crc;
} cache_t;
typedef struct {
    cache_t data;
    int status;
    bool force, done;
    unsigned generation;
} wx_job_t;
static wx_job_t job;
static unsigned generation;
static void cache_path(char *p, size_t n) { snprintf(p,n,"%s/wx_cache.json",hal_data_dir()); }
static bool cache_read(cache_t *d)
{
    char path[96]; cache_path(path,sizeof path);
    FILE *f=fopen(path,"rb");
    if (!f) return false;
    location_t loc=d->loc;
    time_t now=d->at;
    bool ok=false;
    if (fread(&d->tag,1,sizeof d->tag,f)==sizeof d->tag && d->tag==0x3458574b) {
        rewind(f);
        ok=fread(d,1,sizeof *d,f)==sizeof *d &&
           d->crc==kc_crc32(0,d,offsetof(cache_t,crc)) &&
           !strncmp(loc.city,d->loc.city,sizeof loc.city) &&
           d->loc.lat==loc.lat && d->loc.lon==loc.lon && wx_cache_valid(d->at,now) &&
           d->wx.n_hours>0 && d->wx.n_hours<=24 && d->wx.n_days>0 && d->wx.n_days<=3;
        for (int i=0;ok && i<d->wx.n_days;i++) ok=(unsigned)d->wx.days[i].wday<7;
    } else {
        rewind(f);
        long long ts; char city[64];
        if (fscanf(f,"%lld %63[^\n]\n",&ts,city)==2 && !strcmp(city,loc.city) && wx_cache_valid(ts,now)) {
            long offset=ftell(f);
            fseek(f,0,SEEK_END);
            long n=ftell(f)-offset;
            char *buf=n>0 && n<=32768 ? malloc(n+1) : NULL;
            if (buf) {
                fseek(f,offset,SEEK_SET); buf[n]=0;
                ok=fread(buf,1,n,f)==(size_t)n && wx_parse_forecast(buf,&d->wx);
                free(buf); d->at=ts;
            }
        }
    }
    fclose(f);
    if (!ok) { d->loc=loc; d->at=now; }
    return ok;
}
void weather_cache_clear(void)
{
    char path[96]; cache_path(path,sizeof path);
    __atomic_add_fetch(&generation,1,__ATOMIC_RELEASE);
    remove(path);
}
static void worker(void *arg)
{
    wx_job_t *j=arg;
    cache_t *d=&j->data;
    if (!j->force && cache_read(d)) j->status=200;
    else {
        char url[400];
        wx_build_forecast_url(url,sizeof url,d->loc.lat,d->loc.lon);
        char *body=hal_http_get_sync(url,&j->status);
        if (j->status==200 && (!body || !wx_parse_forecast(body,&d->wx))) j->status=-2;
        free(body);
        if (j->status==200 && j->generation==__atomic_load_n(&generation,__ATOMIC_ACQUIRE)) {
            char path[96]; cache_path(path,sizeof path);
            d->tag=0x3458574b; d->crc=kc_crc32(0,d,offsetof(cache_t,crc));
            FILE *f=fopen(path,"wb");
            if (f) { bool ok=fwrite(d,1,sizeof *d,f)==sizeof *d; if (fclose(f) || !ok) remove(path); }
            if (j->generation!=__atomic_load_n(&generation,__ATOMIC_ACQUIRE)) remove(path);
        }
    }
    __atomic_store_n(&j->done,true,__ATOMIC_RELEASE);
}
static void fetch(bool force);
static void apply_result(lv_timer_t *t)
{
    if (!__atomic_load_n(&job.done,__ATOMIC_ACQUIRE) || nav_transition_active() ||
        s_drag || (s_sheet && lv_anim_get(s_sheet,NULL)) || (s_hours && lv_obj_is_scrolling(s_hours))) return;
    lv_timer_delete(t);
    s_loading=false;
    if (!matches(&job.data.loc) || job.generation!=__atomic_load_n(&generation,__ATOMIC_ACQUIRE)) {
        if (s_root) fetch(false);
        return;
    }
    if (job.status==200) {
        bool changed=!s_fetched || memcmp(&s_wx,&job.data.wx,sizeof s_wx)!=0;
        s_wx=job.data.wx; s_location=job.data.loc; s_fetched=job.data.at; s_err[0]=0;
        if (s_root && job.force) {
            struct tm tm; hal_time_now(&tm); char b[32];
            snprintf(b,sizeof b,"已更新 %02d:%02d",tm.tm_hour,tm.tm_min); toast_say(b,1600);
        }
        if (s_root && (changed || s_sheet)) build();
    } else {
        snprintf(s_err,sizeof s_err,"%s",job.status==-2 ? "天气数据异常" : "天气获取失败，请刷新");
        if (s_root && s_fetched) toast_say("更新失败",1600);
        if (s_root && !s_fetched) { toast_say("",0); build(); }
    }
}
static void fetch(bool force)
{
    if (s_loading || (!force && s_fetched && matches(&s_location) && wx_cache_valid(s_fetched,now_t()))) return;
    job=(wx_job_t){.data={.loc=current_city(),.at=now_t()},.force=force,
        .generation=__atomic_load_n(&generation,__ATOMIC_ACQUIRE)};
    lv_timer_t *timer=lv_timer_create(apply_result,32,NULL);
    if (!timer || !hal_weather_run(worker,&job)) {
        if (timer) lv_timer_delete(timer);
        snprintf(s_err,sizeof s_err,"内存不足，请重试");
        toast_say(s_err,1600); return;
    }
    s_loading=true;
    if (force) toast_say("正在更新",0);
}

static void refresh_cb(lv_event_t *e) { (void)e; fetch(true); }
static void city_cb(lv_event_t *e) { (void)e; nav_go(&PAGE_CITY, NULL, VIA_SUB); }
static void make_sheet(void);
static lv_point_t s_p0;
static int s_start_y, s_last_y;
static uint32_t s_last_ms;
static float s_vy;
static bool s_cancel, s_ignore_click;
static void sheet_set(bool open)
{
    if (!s_fetched) return;
    if (!s_sheet) make_sheet();
    s_sheet_open=open;
    lv_obj_update_layout(s_sheet);
    int from=lv_obj_get_y(s_sheet), to=open ? 50 : 240;
    lv_anim_delete(s_sheet,NULL);
    if (from==to) return;
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a,s_sheet);
    lv_anim_set_exec_cb(&a,(lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_values(&a,from,to);
    extern int kapi_anim_speed(void);
    lv_anim_set_duration(&a,(90+LV_ABS(to-from)*3/4)*100/kapi_anim_speed());
    lv_anim_set_path_cb(&a,lv_anim_path_ease_out);
    lv_anim_start(&a);
}
static void more_cb(lv_event_t *e)
{
    if (lv_event_get_target(e)==s_sheet && s_ignore_click) return;
    sheet_set(!s_sheet_open);
}
static void swipe_ev(lv_event_t *e)
{
    lv_event_code_t c=lv_event_get_code(e);
    if (c==LV_EVENT_PRESS_LOST || c==LV_EVENT_INDEV_RESET) {
        bool interrupted=s_drag;
        if (interrupted && c==LV_EVENT_INDEV_RESET && lv_event_get_param(e))
            lv_indev_wait_release(lv_event_get_param(e));
        s_drag=false; s_ignore_click=true;
        if (interrupted && s_sheet) sheet_set(s_sheet_open);
        return;
    }
    if (!s_fetched || !lv_indev_active()) return;
    lv_point_t p; lv_indev_get_point(lv_indev_active(),&p);
    uint32_t now=lv_tick_get();
    if (c==LV_EVENT_PRESSED) {
        s_p0=p; s_drag=s_cancel=s_ignore_click=false; s_vy=0;
        s_last_ms=now; s_last_y=p.y;
        s_start_y=s_sheet ? lv_obj_get_y(s_sheet) : 240;
        if (s_sheet) lv_anim_delete(s_sheet,NULL);
        return;
    }
    int dy=p.y-s_p0.y, dx=p.x-s_p0.x;
    if (!s_drag && LV_ABS(dx)>7 && LV_ABS(dx)>LV_ABS(dy)) s_cancel=true;
    if (!s_cancel && !s_drag && LV_ABS(dy)>6 && (dy<0 || s_start_y<240)) {
        s_drag=s_ignore_click=true;
        if (!s_sheet) make_sheet();
    }
    if (s_drag) {
        int y=LV_CLAMP(50,s_start_y+dy,240);
        lv_obj_set_y(s_sheet,y);
        if (now!=s_last_ms && p.y!=s_last_y) {
            s_vy=(float)(p.y-s_last_y)/(now-s_last_ms);
            s_last_ms=now; s_last_y=p.y;
        }
        if (c==LV_EVENT_RELEASED) {
            s_drag=false;
            bool flick=now-s_last_ms<80 && fabsf(s_vy)>.45f && LV_ABS(dy)>14;
            sheet_set(flick ? s_vy<0 : s_sheet_open ? y<106 : y<184);
        }
    } else if (c==LV_EVENT_RELEASED && s_sheet) sheet_set(s_sheet_open);
}
static void track_swipe(lv_obj_t *o)
{
    lv_obj_add_flag(o,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(o,swipe_ev,LV_EVENT_PRESSED,NULL);
    lv_obj_add_event_cb(o,swipe_ev,LV_EVENT_PRESSING,NULL);
    lv_obj_add_event_cb(o,swipe_ev,LV_EVENT_RELEASED,NULL);
    lv_obj_add_event_cb(o,swipe_ev,LV_EVENT_PRESS_LOST,NULL);
    lv_obj_add_event_cb(o,swipe_ev,LV_EVENT_INDEV_RESET,NULL);
}
static const char *WK[] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};

static void build(void)
{
    int scroll=s_hours ? lv_obj_get_scroll_x(s_hours) : 0;
    s_hours=NULL;
    if (s_sheet) lv_obj_delete(s_sheet);
    lv_obj_clean(s_body);
    s_sheet = NULL;
    if (!s_fetched) {
        lv_obj_t *l = kui_label(s_body, s_loading ? "正在获取天气…" : (s_err[0] ? s_err : "点右上角刷新获取天气"), F_BODY_M, T.on_surface_var);
        lv_obj_align(l, LV_ALIGN_CENTER, 0, -10);
        return;
    }
    const wx_data_t *w = &s_wx;
    wx_kind_t k = wx_kind(w->code, w->is_day);
    tint_update(k);
    /* r3.2 按原型量尺（sim/proto_rects.py weather）逐项对齐；坐标为整屏坐标，s_body 顶在 y=40。
     * 主区 A：76px 温度（DejaVu Sans，字距 −3.5≈−3）+ 32px「°」字形（主题色）+ 46px 图标 */
    char b[48];
    const int Y0 = 40;
    lv_obj_t *t = kui_label(s_body, "", &kobi_font_l76, T.on_surface);
    snprintf(b, sizeof b, "%d", kapi_temp_round(w->temp, g_ext.unit));   /* r4.0 weather.unit：°F 时先换算再四舍五入 */ lv_label_set_text(t, b);
    lv_obj_set_style_text_letter_space(t, -3, 0);
    kui_place_baseline(t, 20, 109 - Y0);
    lv_obj_update_layout(t);
    int tw = lv_obj_get_width(t) + 3 - 4;              /* 去掉末字后的字距，再按原型 .wdg margin-left −.1em（≈−3px） */
    lv_obj_t *deg = kui_label(s_body, "°", &kobi_font_d32, T.primary);
    kui_place_baseline(deg, 20 + tw, 77 - Y0);
    lv_obj_t *ic = kui_wx_icon(s_body, wx_icon_name(k), 46);
    lv_obj_set_pos(ic, 20 + tw + 14, 55 - Y0);   /* .wrow gap 4px（° 字形右侧留白已含） */
    /* 副行：天气 13px/600 · 分隔点 · 最高 / 最低 12px */
    lv_obj_t *d1 = kui_label(s_body, wx_text(w->code), &kobi_font_b13, T.on_surface);
    kui_place_baseline(d1, 23, 140 - Y0);
    lv_obj_update_layout(d1);
    int x = 23 + lv_obj_get_width(d1) + 7;
    lv_obj_t *sep = kui_obj(s_body); lv_obj_set_size(sep, 3, 3); lv_obj_set_style_radius(sep, 2, 0);
    lv_obj_set_style_bg_color(sep, T.outline_var, 0); lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
    lv_obj_set_pos(sep, x, 134 - Y0);
    x += 3 + 7;
    snprintf(b, sizeof b, "最高 %d°", kapi_temp_round(w->today_max, g_ext.unit));
    lv_obj_t *hi_l = kui_label(s_body, b, F_BODY_M, T.on_surface_var);
    kui_place_baseline(hi_l, x, 140 - Y0);
    lv_obj_update_layout(hi_l);
    x += lv_obj_get_width(hi_l) + 8;
    snprintf(b, sizeof b, "最低 %d°", kapi_temp_round(w->today_min, g_ext.unit));
    lv_obj_t *lo_l = kui_label(s_body, b, F_BODY_M, T.on_surface_var);
    kui_place_baseline(lo_l, x, 140 - Y0);
    /* 逐小时：52px 一列，三行（时间 10.5px / 20px 图标 / 温度 14px），当前小时主题色加粗 */
    lv_obj_t *hr = s_hours = lv_obj_create(s_body);
    lv_obj_remove_style_all(hr);
    lv_obj_set_pos(hr, 0, 159 - Y0); lv_obj_set_size(hr, 320, 68);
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
        lv_obj_t *l1 = kui_label(c, now ? "现在" : b, now ? &kobi_font_b11 : F_BODY_S, now ? T.primary : T.on_surface_var);
        lv_obj_set_width(l1,52);
        lv_obj_set_style_text_align(l1,LV_TEXT_ALIGN_CENTER,0);
        kui_place_baseline(l1,0,12);
        lv_obj_t *wi = kui_wx_icon(c, wx_icon_name(wx_kind(h->code, h->is_day)), 20);
        lv_obj_set_pos(wi, 16, 180 - 160);
        snprintf(b, sizeof b, "%d°", kapi_temp_round(h->temp, g_ext.unit));
        lv_obj_t *l3 = kui_label(c, b, now ? &kobi_font_b14 : &kobi_font_d14, now ? T.primary : T.on_surface);
        lv_obj_set_width(l3,52);
        lv_obj_set_style_text_align(l3,LV_TEXT_ALIGN_CENTER,0);
        kui_place_baseline(l3,0,58);
    }
    /* 上箭头：展开 3 天 */
    lv_obj_t *more = kui_obj(s_body);
    lv_obj_add_flag(more, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(more, 48, 22); lv_obj_set_pos(more, 136, 218 - 40);   /* 图标 16px 在 (152,221) */
    lv_obj_t *mi = kui_icon(more, "chevu", 16, T.on_surface_var);
    lv_obj_set_style_image_opa(mi, 140, 0);
    lv_obj_center(mi);
    lv_obj_add_event_cb(more, more_cb, LV_EVENT_CLICKED, NULL);
    if (scroll>0) { lv_obj_update_layout(hr); lv_obj_scroll_to_x(hr,scroll,LV_ANIM_OFF); }
    if (s_sheet_open) make_sheet();
}
static void make_sheet(void)
{
    const wx_data_t *w=&s_wx;
    char b[96];
    s_sheet = kui_obj(s_root);
    track_swipe(s_sheet);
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
        snprintf(b, sizeof b, "%d°", kapi_temp_round(d->tmin, g_ext.unit));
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
        snprintf(b, sizeof b, "%d°", kapi_temp_round(d->tmax, g_ext.unit));
        lv_obj_t *h2 = kui_label(s_sheet, b, &kobi_font_b12, T.on_surface);
        lv_obj_set_pos(h2, 320 - 22 - 30, y + 12);
    }
    struct tm tm; time_t ft = s_fetched; localtime_r(&ft, &tm);
    if (w->simulated) snprintf(b, sizeof b, "模拟数据 · %02d:%02d 更新", tm.tm_hour, tm.tm_min);   /* 与原型同一措辞 */
    else snprintf(b, sizeof b, "Open-Meteo · 更新于 %02d:%02d", tm.tm_hour, tm.tm_min);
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
        snprintf(b, sizeof b, "室内 %.1f° · 湿度 %.0f%%（板载传感器）", kapi_temp_conv(it, g_ext.unit), ih); kui_label(in, b, F_BODY_S, T.on_surface);
    }
}

static void create(lv_obj_t *root, void *param)
{
    (void)param;
    s_root = root;
    s_sheet_open = false;
    if (!matches(&s_location)) { s_fetched=0; s_err[0]=0; }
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
    kui_label(cb, g_set.city, &kobi_font_b15, T.on_surface);
    kui_icon(cb, "chevd", 14, T.on_surface_var);
    lv_obj_add_event_cb(cb, city_cb, LV_EVENT_CLICKED, NULL);
    s_toast = kui_label(bar, "", &kobi_font_r11, T.on_surface_var);
    lv_obj_set_flex_grow(s_toast, 1);
    lv_obj_set_style_text_align(s_toast, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_t *rb = kui_ibtn(bar, "refresh", 20, IB_PLAIN, refresh_cb, NULL);
    lv_obj_set_style_margin_right(rb, 2, 0);
    s_body = kui_obj(root);
    lv_obj_set_pos(s_body, 0, 40); lv_obj_set_size(s_body, 320, 200);
    track_swipe(s_body);
    fetch(false);
    build();
}
static void destroy(void)
{
    if (s_toast_t) { lv_timer_delete(s_toast_t); s_toast_t=NULL; }
    s_drag=false;
    s_root=s_body=s_hours=s_toast=s_sheet=NULL;
}
const kui_page_def_t PAGE_WEATHER = {"weather", create, destroy, false};

/* 模拟器 / 测试注入数据 */
bool weather_snapshot(wx_data_t *w,time_t *fetched)
{
    if (!s_fetched || !matches(&s_location)) {
        cache_t d={.loc=current_city(),.at=now_t()};
        if (s_loading || !cache_read(&d)) { *fetched=0; return false; }
        *w=d.wx; *fetched=d.at; return true;
    }
    *w=s_wx; *fetched=s_fetched; return true;
}
void weather_refresh_now(void) { fetch(true); }
void weather_inject(const wx_data_t *w, time_t at) { s_wx = *w; s_fetched = at; s_location=current_city(); }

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
static uintptr_t search_id;
static void geo_got(int n, const wx_place_t *res, void *ud)
{
    if (!s_list || (uintptr_t)ud != search_id) return;
    if (n < 0) { s_nres = 0; show_list(); }
    if (n == -2) { kui_toast("请至少输入 2 个字"); return; }
    if (n < 0) { kui_toast("搜索失败：网络或证书问题，请检查 Wi-Fi 后重试"); return; }
    s_nres = n > 8 ? 8 : n; for (int i = 0; i < s_nres; i++) s_res[i] = res[i];
    if (!s_nres) kui_toast("没有找到这个城市（可试试拼音，如 hangzhou）");
    show_list();
}
static void search_done(const char *text, void *ud)
{
    (void)ud;
    if (!text || !*text) return;
    kui_toast("正在搜索…");
    hal_geo_search_async(text, geo_got, (void *)++search_id);   /* r4.3.2：去后缀 + 排序（wx_geo_search），独立任务联网 */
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
static void city_destroy(void) { search_id++; s_list = NULL; }
const kui_page_def_t PAGE_CITY = {"city", city_create, city_destroy, false};
