/* Kobi Store（占位：无商店服务器）/ 通知中心 / 对话记忆（聊天记录、长期记忆）/ 默认模型 */
#include "kui.h"
#include "cJSON.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <time.h>
#include <math.h>

extern void nav_back_cb(lv_event_t *e);

/* ======================= Kobi Store（占位） ======================= */
typedef struct { const char *id, *name, *cat, *desc, *dev, *size, *ver, *icon, *perm; char c; } sapp_t;
static const sapp_t SA[] = {
    {"words", "单词卡", "学习", "每天几张卡片记单词", "Kobi Lab", "320 KB", "1.2.0", "badge", "本地存储", 's'},
    {"quote", "每日一句", "趣味", "早晨显示一句短句", "Moon Studio", "96 KB", "2.0.1", "chat", "网络", 'a'},
    {"noise", "白噪音", "效率", "雨声、海浪与风声", "Calm Co.", "1.4 MB", "1.0.4", "wave", "音频输出", 't'},
    {"habit", "习惯打卡", "效率", "简单记录每日习惯", "Kobi Lab", "210 KB", "0.9.3", "check", "本地存储、通知", 'r'},
    {"fx", "汇率换算", "工具", "常用货币快速换算", "Tiny Tools", "150 KB", "1.1.0", "swap", "网络", 'p'},
    {"terms", "节气", "学习", "二十四节气与物候", "Moon Studio", "180 KB", "1.0.0", "sun", "无", 't'},
    {"game2048", "2048", "趣味", "滑动合并数字方块", "Kobi", "随固件", "内置", "apps", "本地存储", 'a'},
    {"breath", "呼吸练习", "效率", "跟随节奏放松一分钟", "Calm Co.", "120 KB", "1.3.0", "drop", "无", 's'},
    {"world", "世界时钟", "工具", "查看多个城市时间", "Tiny Tools", "140 KB", "2.2.0", "globe", "网络", 'n'},
};
#define NSA (int)(sizeof SA / sizeof SA[0])
static void ccol(char c, lv_color_t *bg, lv_color_t *fg)
{
    switch (c) { case 'p': *bg = T.primary_c; *fg = T.on_primary_c; break; case 's': *bg = T.secondary_c; *fg = T.on_secondary_c; break;
    case 't': *bg = T.tertiary_c; *fg = T.on_tertiary_c; break; case 'a': *bg = T.apricot_c; *fg = T.on_apricot_c; break;
    case 'r': *bg = T.rose_c; *fg = T.on_rose_c; break; default: *bg = T.sc_high; *fg = T.on_surface; }
}
static lv_obj_t *app_icon(lv_obj_t *p, const sapp_t *a, int sz)
{
    lv_color_t bg, fg; ccol(a->c, &bg, &fg);
    lv_obj_t *s = kui_obj(p); lv_obj_set_size(s, sz, sz);
    lv_obj_t *im = lv_image_create(s); lv_image_set_src(im, m3_shape_img("squircle", sz));
    lv_obj_set_style_image_recolor(im, bg, 0); lv_obj_set_style_image_recolor_opa(im, LV_OPA_COVER, 0);
    lv_obj_t *ic = kui_icon(s, a->icon, sz > 40 ? 24 : 20, fg); lv_obj_center(ic);
    return s;
}
static const char *s_cat = "全部";
static lv_obj_t *s_cats, *s_sl;
static void store_draw(void);
static void cat_cb(lv_event_t *e) { s_cat = (const char *)lv_event_get_user_data(e); store_draw(); }
static void open_2048(lv_event_t *e) { (void)e; nav_go(&PAGE_GAME2048, NULL, VIA_SUB); }
static void detail_cb(lv_event_t *e) { nav_go(&PAGE_STORE_DETAIL, lv_event_get_user_data(e), VIA_SUB); }
static void get_cb(lv_event_t *e) { (void)e; kui_toast("商店下载需要服务器，固件中为占位"); }
static void srow(lv_obj_t *list, int i)
{
    const sapp_t *a = &SA[i];
    lv_obj_t *r = kui_obj(list); lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(r, lv_pct(100), 54); lv_obj_set_style_pad_hor(r, 12, 0); lv_obj_set_style_radius(r, 16, 0);
    lv_obj_set_style_bg_color(r, T.sc_low, LV_STATE_PRESSED); lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, 10, 0);
    app_icon(r, a, 40);
    lv_obj_t *c = kui_obj(r); lv_obj_set_size(c, LV_SIZE_CONTENT, LV_SIZE_CONTENT); lv_obj_set_flex_grow(c, 1);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_translate_y(c, -1, 0);   /* r3.2：量尺校正（原型文字列高 1px） */
    kui_label(c, a->name, &kobi_font_b12, T.on_surface);
    kui_label(c, a->desc, &kobi_font_r11, T.on_surface_var);
    bool builtin = !strcmp(a->id, PAGE_GAME2048.id);
    lv_obj_t *g = kui_btn(r, NULL, builtin ? "打开" : "获取", BTN_PTONAL, builtin ? open_2048 : get_cb, NULL);
    lv_obj_set_height(g, 32); lv_obj_set_style_pad_hor(g, 14, 0);
    lv_obj_add_event_cb(r, builtin ? open_2048 : detail_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
}
static void store_draw(void)
{
    lv_obj_clean(s_cats);
    static const char *C[] = {"全部", "工具", "效率", "学习", "趣味"};
    for (int i = 0; i < 5; i++) {
        bool on = !strcmp(C[i], s_cat);
        lv_obj_t *b = kui_chip(s_cats, C[i], on, cat_cb, (void *)C[i]);   /* 原型 .chip：选中项无勾 */
        if (on) lv_obj_delete(lv_obj_get_child(b, 0));
    }
    lv_obj_clean(s_sl);
    for (int i = 0; i < NSA; i++) if (!strcmp(s_cat, "全部") || !strcmp(s_cat, SA[i].cat)) srow(s_sl, i);
    lv_obj_t *n = kui_label(s_sl, "商店目录为固件内置示例；下载和安装需要商店服务器，当前为占位。", &kobi_font_r11, T.on_surface_var);
    lv_obj_set_width(n, 280); lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(n, 12, 0); lv_obj_set_style_text_opa(n, 170, 0);
}
static void search_go(lv_event_t *e) { (void)e; nav_go(&PAGE_STORE_SEARCH, NULL, VIA_SUB); }
static void mine_go(lv_event_t *e) { (void)e; nav_go(&PAGE_STORE_APPS, NULL, VIA_SUB); }
static void store_create(lv_obj_t *root, void *p)
{
    (void)p;
    lv_obj_t *right; kui_bar(root, "Kobi Store", &right);
    kui_ibtn(right, "search", 20, IB_PLAIN, search_go, NULL);
    kui_ibtn(right, "apps", 20, IB_PLAIN, mine_go, NULL);
    s_cats = kui_obj(root); lv_obj_set_pos(s_cats, 12, 40); lv_obj_set_size(s_cats, 308, 34);
    lv_obj_set_flex_flow(s_cats, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(s_cats, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER); lv_obj_set_style_pad_column(s_cats, 6, 0);
    s_sl = kui_scroll_body(root, 76); lv_obj_set_style_pad_hor(s_sl, 0, 0); lv_obj_set_style_pad_row(s_sl, 0, 0);
    store_draw();
}
static void store_destroy(void) { s_cats = s_sl = NULL; }
const kui_page_def_t PAGE_STORE = {"store", store_create, store_destroy, false};

/* 截图示意卡（原型 shot()：128×96，同色系块面） */
static void shot_card(lv_obj_t *p, const sapp_t *a, int i)
{
    lv_color_t bg, fg; ccol(a->c, &bg, &fg);
    lv_color_t ac = a->c == 'n' ? T.outline : a->c == 'p' ? T.primary : a->c == 's' ? T.secondary : a->c == 't' ? T.tertiary : a->c == 'a' ? T.apricot : T.rose;
    lv_obj_t *c = kui_obj(p); lv_obj_set_size(c, 128, 96); lv_obj_set_style_radius(c, 14, 0);
    lv_obj_set_style_bg_color(c, bg, 0); lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
#define RR(x, y, w, h, r, col, o) do { lv_obj_t *q = kui_obj(c); lv_obj_set_pos(q, x, y); lv_obj_set_size(q, w, h); lv_obj_set_style_radius(q, r, 0); lv_obj_set_style_bg_color(q, col, 0); lv_obj_set_style_bg_opa(q, o, 0); } while (0)
    RR(10, 10, 50 + i * 14, 8, 4, ac, 140);
    RR(10, 26, 108, 30 - i * 4, 8, T.sc_lowest, 217);
    for (int j = 0; j < 3; j++) RR(10 + j * 37, 64 - i * 4, 31, 22 + i * 4, 7, ac, (lv_opa_t)((.18f + j * .12f) * 255));
    RR(95 - i * 20, 9, 10, 10, 5, ac, 204);
#undef RR
}
static void sd_create(lv_obj_t *root, void *p)
{
    const sapp_t *a = &SA[(int)(intptr_t)p % NSA];
    kui_bar(root, "", NULL);
    lv_obj_t *b = kui_scroll_body(root, 40); lv_obj_set_style_pad_hor(b, 14, 0); lv_obj_set_style_pad_row(b, 0, 0); lv_obj_set_style_pad_bottom(b, 14, 0);
    lv_obj_t *h = kui_obj(b); lv_obj_set_size(h, lv_pct(100), 54);
    lv_obj_t *ic = app_icon(h, a, 54); lv_obj_set_pos(ic, 0, 0);
    lv_obj_t *n = kui_label(h, a->name, &kobi_font_r16, T.on_surface); lv_obj_set_pos(n, 66, 7);
    char t[80]; snprintf(t, sizeof t, "%s · %s", a->dev, a->cat);
    lv_obj_t *d = kui_label(h, t, F_BODY_S, T.on_surface_var); lv_obj_set_pos(d, 66, 29);
    /* 获取：没有商店服务器，点按说明原因（见 NOTES「无法实现」） */
    lv_obj_t *g = kui_btn(b, "download", "获取", BTN_FILLED, get_cb, NULL); lv_obj_set_width(g, lv_pct(100));
    lv_obj_set_style_margin_top(g, 8, 0); lv_obj_set_style_margin_bottom(g, 10, 0);
    lv_obj_t *hs = kui_obj(b); lv_obj_set_size(hs, lv_pct(100), 96);
    lv_obj_add_flag(hs, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(hs, LV_DIR_HOR); lv_obj_set_scrollbar_mode(hs, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(hs, LV_FLEX_FLOW_ROW); lv_obj_set_style_pad_column(hs, 8, 0);
    for (int i = 0; i < 3; i++) shot_card(hs, a, i);
    snprintf(t, sizeof t, "%s。", a->desc);
    lv_obj_t *ds = kui_label(b, t, F_BODY_M, T.on_surface); lv_obj_set_style_margin_top(ds, 10, 0); lv_obj_set_style_margin_bottom(ds, 8, 0);
    lv_obj_t *l = kui_list(b);
    const char *K[] = {"版本", "大小", "权限"}, *V[] = {a->ver, a->size, a->perm};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *r = kui_row(l, NULL, K[i], NULL, false, NULL, NULL); lv_obj_set_height(r, 34);
        lv_obj_set_style_text_font(lv_obj_get_child(r, 0), F_BODY_S, 0); lv_obj_set_style_text_color(lv_obj_get_child(r, 0), T.on_surface_var, 0);
        kui_label(r, V[i], &kobi_font_b11, T.on_surface);
    }
    kui_list_done(l);
    lv_obj_t *nt = kui_label(b, "固件不含应用下载与安装运行时（需商店服务器）", &kobi_font_r11, T.on_surface_var); lv_obj_set_style_text_opa(nt, 178, 0); lv_obj_set_style_margin_top(nt, 6, 0);
}
const kui_page_def_t PAGE_STORE_DETAIL = {"storeDetail", sd_create, NULL, false};

static char s_sq[48]; static lv_obj_t *s_sres, *s_sqv;
static void ss_draw(void);
static void sq_done(const char *t, void *ud) { (void)ud; if (t) { snprintf(s_sq, sizeof s_sq, "%s", t); if (s_sres) ss_draw(); } }
static void sq_cb(lv_event_t *e) { (void)e; kui_keyboard_open("搜索应用", s_sq, false, sq_done, NULL); }
static void chip_cb(lv_event_t *e) { snprintf(s_sq, sizeof s_sq, "%s", (const char *)lv_event_get_user_data(e)); ss_draw(); }
static void chip_fix(lv_obj_t *c, const char *icon);
static void ss_draw(void)
{
    lv_label_set_text(s_sqv, s_sq[0] ? s_sq : "搜索应用");
    lv_obj_set_style_text_opa(s_sqv, s_sq[0] ? 255 : 140, 0);
    lv_obj_clean(s_sres);
    if (!s_sq[0]) {
        static const char *rec[] = {"时钟", "白噪音"}, *hot[] = {"2048", "单词卡", "呼吸练习"};
        lv_obj_t *l = kui_label(s_sres, "最近搜索", &kobi_font_b12, T.primary); lv_obj_set_style_pad_left(l, 20, 0); lv_obj_set_style_margin_top(l, 2, 0);
        lv_obj_t *r = kui_obj(s_sres); lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT); lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP); lv_obj_set_style_pad_hor(r, 14, 0); lv_obj_set_style_pad_column(r, 6, 0);
        for (int i = 0; i < 2; i++) { lv_obj_t *c = kui_btn(r, "hist", rec[i], BTN_OUTLINE, chip_cb, (void *)rec[i]); chip_fix(c, "hist"); }
        l = kui_label(s_sres, "热门", &kobi_font_b12, T.primary); lv_obj_set_style_pad_left(l, 20, 0); lv_obj_set_style_margin_top(l, 6, 0);
        r = kui_obj(s_sres); lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT); lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP); lv_obj_set_style_pad_hor(r, 14, 0); lv_obj_set_style_pad_column(r, 6, 0);
        for (int i = 0; i < 3; i++) { lv_obj_t *c = kui_btn(r, "trend", hot[i], BTN_OUTLINE, chip_cb, (void *)hot[i]); chip_fix(c, "trend"); }
        return;
    }
    int n = 0;
    for (int i = 0; i < NSA; i++) if (strstr(SA[i].name, s_sq) || strstr(SA[i].desc, s_sq) || strstr(SA[i].cat, s_sq)) { srow(s_sres, i); n++; }
    if (!n) { lv_obj_t *e = kui_obj(s_sres); lv_obj_set_size(e, lv_pct(100), 120); lv_obj_t *i = kui_icon(e, "search", 24, T.on_surface_var); lv_obj_center(i); }
}
static void chip_fix(lv_obj_t *c, const char *icon)
{
    /* 原型芯片：高 32、紧凑内边距、圆角 10、文字色 on_surface，图标 14 */
    lv_obj_set_height(c, 32); lv_obj_set_style_radius(c, 10, 0);
    lv_obj_set_style_pad_hor(c, 10, 0); lv_obj_set_style_pad_column(c, 4, 0);
    for (uint32_t k = 0; k < lv_obj_get_child_count(c); k++) {
        lv_obj_t *ch = lv_obj_get_child(c, k);
        if (lv_obj_check_type(ch, &lv_label_class)) lv_obj_set_style_text_color(ch, T.on_surface, 0);
        else { lv_obj_set_size(ch, 14, 14); kui_icon_set(ch, icon, 14); }
    }
}
static void ss_create(lv_obj_t *root, void *p)
{
    (void)p;
    lv_obj_t *bar = kui_obj(root); lv_obj_set_size(bar, 320, 40);
    lv_obj_t *bk = kui_ibtn(bar, "back", 22, IB_PLAIN, nav_back_cb, NULL); lv_obj_set_pos(bk, 4, 2);
    lv_obj_t *f = kui_obj(bar); lv_obj_add_flag(f, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(f, 44, 3); lv_obj_set_size(f, 266, 34);
    lv_obj_set_style_radius(f, 17, 0); lv_obj_set_style_bg_color(f, T.sc_high, 0); lv_obj_set_style_bg_opa(f, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(f, 12, 0); lv_obj_set_flex_flow(f, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(f, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(f, 8, 0);
    kui_icon(f, "search", 16, T.on_surface_var);
    s_sqv = kui_label(f, "", F_BODY_M, T.on_surface);
    lv_obj_add_event_cb(f, sq_cb, LV_EVENT_CLICKED, NULL);
    s_sres = kui_scroll_body(root, 44); lv_obj_set_style_pad_hor(s_sres, 0, 0); lv_obj_set_style_pad_row(s_sres, 6, 0);
    ss_draw();
}
static void ss_destroy(void) { s_sres = NULL; }
const kui_page_def_t PAGE_STORE_SEARCH = {"storeSearch", ss_create, ss_destroy, false};

static void sa_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "商店应用", NULL);
    lv_obj_t *e = kui_obj(root); lv_obj_set_size(e, 280, 120); lv_obj_align(e, LV_ALIGN_CENTER, 0, 16);
    lv_obj_t *i = kui_icon(e, "bag", 24, T.on_surface_var); lv_obj_align(i, LV_ALIGN_TOP_MID, 0, 20); lv_obj_set_style_image_opa(i, 140, 0);
    lv_obj_t *l = kui_label(e, "还没有从商店安装的应用", F_BODY_M, T.on_surface_var); lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 56);
}
const kui_page_def_t PAGE_STORE_APPS = {"storeApps", sa_create, NULL, false};

/* ======================= 通知中心 ======================= */
typedef struct { char icon[12], title[48], text[96]; time_t ts; bool read; char page[16]; int param; } notif_t;
static notif_t NF[30]; static int NNF;
#ifdef KOBI_SIM
int kui_sim_notif_count(void) { return NNF; }
#endif
void notif_add(const char *icon, const char *title, const char *text);
void notif_add2(const char *icon, const char *title, const char *text, const char *page, int param)
{
    notif_add(icon, title, text);
    snprintf(NF[0].page, sizeof NF[0].page, "%s", page ? page : ""); NF[0].param = param;
}
void notif_add(const char *icon, const char *title, const char *text)
{
    if (NNF == 30) NNF--;
    memmove(&NF[1], &NF[0], sizeof(notif_t) * NNF); NNF++;
    struct tm tm; hal_time_now(&tm);
    snprintf(NF[0].icon, sizeof NF[0].icon, "%s", icon ? icon : "bell");
    snprintf(NF[0].title, sizeof NF[0].title, "%s", title); snprintf(NF[0].text, sizeof NF[0].text, "%s", text ? text : "");
    NF[0].ts = mktime(&tm); NF[0].read = false; NF[0].page[0] = 0; NF[0].param = 0;
}
static lv_obj_t *s_nl;
static void nl_draw(void);
static lv_point_t s_np0, s_nlast; static lv_obj_t *s_ndrag; static uint32_t s_ntl; static float s_nvx, s_nvy; static bool s_nmoved;
/* r4.2 卡片横滑删除（原型 ui.js swipeDelete）：|dx|>90 或 |vx|>.6 px/ms → 带速度甩出（SPR.def）再收起高度（SPR.fast）；否则弹回 */
typedef struct { lv_obj_t *c; int idx; time_t ts; int dir; int h; } nfly_t;
static nfly_t s_fly;
static void fly_apply(float v, void *ud) { (void)ud; if (!s_fly.c) return; lv_obj_set_style_translate_x(s_fly.c, (int32_t)v, 0); lv_obj_set_style_opa(s_fly.c, (lv_opa_t)(LV_CLAMP(0, 1 - fabsf(v) / 320, 1) * 255), 0); }
static void col_apply(float v, void *ud) { (void)ud; if (s_fly.c) lv_obj_set_height(s_fly.c, (int32_t)LV_MAX(0, v)); }
static void col_done(void *ud)
{
    (void)ud;
    int i = s_fly.idx; s_fly.c = NULL;
    if (i >= 0 && i < NNF && NF[i].ts == s_fly.ts) { memmove(&NF[i], &NF[i + 1], sizeof(notif_t) * (NNF - i - 1)); NNF--; }
    if (s_nl) nl_draw();
}
static void fly_done(void *ud) { (void)ud; if (!s_fly.c || !s_nl) { col_done(NULL); return; } s_fly.h = lv_obj_get_height(s_fly.c); nav_anim(s_fly.h, 0, 0, 1400, .9f, col_apply, col_done, NULL); }
static void back_apply(float v, void *ud) { lv_obj_t *c = (lv_obj_t *)ud; if (!s_nl || !lv_obj_is_valid(c)) return; lv_obj_set_style_translate_x(c, (int32_t)v, 0); lv_obj_set_style_opa(c, (lv_opa_t)((1 - LV_MIN(.6f, fabsf(v) / 260)) * 255), 0); }
static void card_ev(lv_event_t *e)
{
    lv_obj_t *c = lv_event_get_current_target(e);
    lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
    lv_event_code_t code = lv_event_get_code(e);
    uint32_t now = lv_tick_get();
    if (code == LV_EVENT_PRESSED) { s_np0 = p; s_nlast = p; s_ntl = now; s_nvx = s_nvy = 0; s_ndrag = c; s_nmoved = false; }
    else if (code == LV_EVENT_PRESSING && s_ndrag == c) {
        nav_vel_update(&s_nvx, &s_nvy, &s_nlast, &s_ntl, p, now);
        int dx = p.x - s_np0.x;
        if (!s_nmoved && LV_ABS(dx) >= 7) s_nmoved = true;
        if (s_nmoved) { lv_obj_set_style_translate_x(c, dx, 0); lv_obj_set_style_opa(c, (lv_opa_t)((1 - LV_MIN(.6f, LV_ABS(dx) / 260.f)) * 255), 0); }
    }
    else if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) && s_ndrag == c) {
        int dx = p.x - s_np0.x;
        s_ndrag = NULL;
        if (now - s_ntl > NAV_VEL_STALE_MS) s_nvx = 0;
        int i = (int)(intptr_t)lv_event_get_user_data(e);
        bool go = code == LV_EVENT_RELEASED && s_nmoved && (LV_ABS(dx) > 90 || fabsf(s_nvx) > .6f);
        if (go && !s_fly.c && i < NNF) {
            int dir = dx ? (dx > 0 ? 1 : -1) : (s_nvx > 0 ? 1 : -1);
            s_fly = (nfly_t){c, i, NF[i].ts, dir, 0};
            nav_anim(dx, dir * 360, s_nvx * 1000, 700, .9f, fly_apply, fly_done, NULL);
        } else if (s_nmoved) {
            nav_anim(dx, 0, s_nvx * 1000, 700, .9f, back_apply, NULL, c);
        } else if (code == LV_EVENT_RELEASED && i < NNF && NF[i].page[0]) {   /* 点按进入对应事项 */
            const kui_page_def_t *pg = kui_page_find(NF[i].page); NF[i].read = true;
            if (pg) nav_go(pg, (void *)(intptr_t)NF[i].param, VIA_SUB);
        }
    }
}
static void nl_draw(void)
{
    lv_obj_clean(s_nl);
    for (int i = 0; i < NNF; i++) {
        lv_obj_t *c = kui_obj(s_nl); lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(c, lv_pct(100), 52);
        lv_obj_set_style_radius(c, 16, 0); lv_obj_set_style_bg_color(c, NF[i].read ? T.sc_low : T.sc_lowest, 0); lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        if (!NF[i].read) { lv_obj_set_style_border_side(c, LV_BORDER_SIDE_LEFT, 0); lv_obj_set_style_border_width(c, 3, 0); lv_obj_set_style_border_color(c, T.primary, 0); }
        lv_obj_t *ic = kui_icon(c, NF[i].icon, 18, T.primary); lv_obj_set_pos(ic, 10, 17);
        lv_obj_t *t = kui_label(c, NF[i].title, &kobi_font_b12, T.on_surface); lv_obj_set_pos(t, 38, 8);
        char rt[24]; kui_rel_time(NF[i].ts, rt, sizeof rt);
        lv_obj_t *tm = kui_label(c, rt, &kobi_font_r11, T.on_surface_var); lv_obj_align(tm, LV_ALIGN_TOP_RIGHT, -10, 8);
        lv_obj_t *x = kui_label(c, NF[i].text, F_BODY_S, T.on_surface_var); lv_obj_set_pos(x, 38, 27);
        lv_label_set_long_mode(x, LV_LABEL_LONG_DOT); lv_obj_set_width(x, 240);
        lv_obj_add_event_cb(c, card_ev, LV_EVENT_ALL, (void *)(intptr_t)i);
        lv_obj_add_flag(c, LV_OBJ_FLAG_PRESS_LOCK);
        lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);
    }
    if (!NNF) { lv_obj_t *e = kui_obj(s_nl); lv_obj_set_size(e, lv_pct(100), 140); lv_obj_t *i = kui_icon(e, "bell", 24, T.on_surface_var); lv_obj_center(i); lv_obj_set_style_image_opa(i, 140, 0); }
}
static void clear_all(lv_event_t *e) { (void)e; NNF = 0; nl_draw(); }
/* r4.2 上滑收起跟手（原型 NC：空白处 / 标题区 / 底部把手上滑，translateY 跟手，收起 p<.75 或 vy<-.35） */
static lv_point_t s_gp0, s_glast; static uint32_t s_gtl; static float s_gvx, s_gvy; static bool s_gon;
static void grip_ev(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
    uint32_t now = lv_tick_get();
    if (c == LV_EVENT_PRESSED) { s_gp0 = p; s_glast = p; s_gtl = now; s_gvx = s_gvy = 0; s_gon = false; return; }
    if (c == LV_EVENT_PRESSING) {
        nav_vel_update(&s_gvx, &s_gvy, &s_glast, &s_gtl, p, now);
        int dx = p.x - s_gp0.x, dy = p.y - s_gp0.y;
        if (!s_gon && LV_ABS(dy) >= 7 && LV_ABS(dy) > LV_ABS(dx)) { s_gon = true; nav_sheet_drag(&PAGE_NOTIF, 0, 0, 0); }
        if (s_gon) nav_sheet_drag(&PAGE_NOTIF, 1, dy, 0);
        return;
    }
    if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        if (now - s_gtl > NAV_VEL_STALE_MS) s_gvy = 0;
        if (s_gon) { s_gon = false; nav_sheet_drag(&PAGE_NOTIF, c == LV_EVENT_RELEASED ? 2 : 3, 0, s_gvy); return; }
        if (c == LV_EVENT_RELEASED && lv_event_get_user_data(e) && LV_ABS(p.y - s_gp0.y) < 6) nav_back();   /* 点把手 = 收起 */
    }
}
static void notif_create(lv_obj_t *root, void *p)
{
    (void)p;
    lv_obj_set_style_bg_color(root, T.notif_bg, 0);
    lv_obj_t *t = kui_label(root, "通知", F_TITLE_M, T.on_surface); lv_obj_set_pos(t, 16, 12);
    lv_obj_t *cl = kui_ibtn(root, "del", 20, IB_PLAIN, clear_all, NULL); lv_obj_set_pos(cl, 276, 2);
    s_nl = kui_scroll_body(root, 40); lv_obj_set_height(s_nl, 172); lv_obj_set_style_pad_row(s_nl, 6, 0);
    lv_obj_t *g = kui_obj(root); lv_obj_add_flag(g, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(g, 320, 28); lv_obj_set_pos(g, 0, 212);
    lv_obj_t *gi = kui_obj(g); lv_obj_set_size(gi, 32, 4); lv_obj_set_style_radius(gi, 2, 0); lv_obj_set_style_bg_color(gi, T.outline_var, 0); lv_obj_set_style_bg_opa(gi, LV_OPA_COVER, 0); lv_obj_center(gi);
    lv_obj_add_event_cb(g, grip_ev, LV_EVENT_ALL, (void *)1);
    lv_obj_add_event_cb(root, grip_ev, LV_EVENT_ALL, NULL);   /* 标题区等空白处上滑也收起 */
    nl_draw();
}
static void notif_destroy(void) { for (int i = 0; i < NNF; i++) NF[i].read = true; s_nl = NULL; s_fly.c = NULL; s_ndrag = NULL; s_gon = false; }
const kui_page_def_t PAGE_NOTIF = {"notif", notif_create, notif_destroy, false};

/* ======================= 对话记忆 ======================= */
static void bento2(lv_obj_t *root, const char *i1, const char *n1, char c1, const kui_page_def_t *p1, const char *i2, const char *n2, char c2, const kui_page_def_t *p2);
static void memory_create(lv_obj_t *root, void *p)
{
    (void)p; kui_bar(root, "对话记忆", NULL);
    static const char *const I[] = {"chat", "bulb"}, *const N[] = {"聊天记录", "长期记忆"};
    const kui_page_def_t *const P[] = {&PAGE_CHATS, &PAGE_LTM};
    kui_bento(root, I, N, "pa", P, 2, 2, 1, false, 96, true);
}
const kui_page_def_t PAGE_MEMORY = {"memory", memory_create, NULL, false};
static void b2_click(lv_event_t *e) { nav_go((const kui_page_def_t *)lv_event_get_user_data(e), NULL, VIA_SUB); }
static void b2card(lv_obj_t *g, const char *icon, const char *name, char c, const kui_page_def_t *pg)
{
    lv_color_t bg, fg; ccol(c, &bg, &fg);
    lv_obj_t *b = kui_obj(g); lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(b, 144, 86); lv_obj_set_style_radius(b, 20, 0); lv_obj_set_style_radius(b, 12, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(b, bg, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0); lv_obj_set_style_pad_all(b, 12, 0);
    lv_obj_t *i = kui_icon(b, icon, 20, fg); lv_obj_align(i, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_t *l = kui_label(b, name, &kobi_font_b12, fg); lv_obj_align(l, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_add_event_cb(b, b2_click, LV_EVENT_CLICKED, (void *)pg);
}
static void bento2(lv_obj_t *root, const char *i1, const char *n1, char c1, const kui_page_def_t *p1, const char *i2, const char *n2, char c2, const kui_page_def_t *p2)
{
    lv_obj_t *g = kui_obj(root); lv_obj_set_pos(g, 12, 86); lv_obj_set_size(g, 296, 90);
    lv_obj_set_flex_flow(g, LV_FLEX_FLOW_ROW); lv_obj_set_style_pad_column(g, 8, 0);
    b2card(g, i1, n1, c1, p1); b2card(g, i2, n2, c2, p2);
}

/* 长期记忆：从提问中按规则提取（与原型 LTM.extract 相同的三条规则），总开关关闭时不删除已有记忆 */
/* r3：记忆条目带来源与状态 —— 自动提取的先「待确认」，确认后才进入请求；可追溯（来源句）、可删除；示例记忆已去掉 */
typedef struct { char t[64]; char src[64]; bool pending; int64_t ts; } lt_t;
static lt_t LT[20]; static int NLT; static bool s_lt_loaded, s_lt_corrupt;
static void lt_save(void)
{
    if (s_lt_corrupt) return;
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < NLT; i++) {
        cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "t", LT[i].t); cJSON_AddStringToObject(o, "src", LT[i].src);
        cJSON_AddBoolToObject(o, "pending", LT[i].pending); cJSON_AddNumberToObject(o, "ts", (double)LT[i].ts); cJSON_AddItemToArray(a, o);
    }
    char *s = cJSON_PrintUnformatted(a); cJSON_Delete(a);
    if (!s) {kui_toast("内存不足，记忆未保存");return;}
    kui_save_file("ltm.json",s);free(s);
}
static void lt_load(void)
{
    if (s_lt_loaded) return; s_lt_loaded = true; NLT = 0;
    char *s = kui_load_file("ltm.json", 64 * 1024, &s_lt_corrupt);
    if (!s) {
        if (kui_demo_on()) { snprintf(LT[0].t, 64, "喜欢晚上画画"); snprintf(LT[0].src, 64, "演示数据"); snprintf(LT[1].t, 64, "早上习惯先喝咖啡"); snprintf(LT[1].src, 64, "演示数据"); NLT = 2; }
        return;
    }
    cJSON *a = cJSON_Parse(s), *o; free(s);
    cJSON_ArrayForEach(o, a) {
        if (NLT >= 20) break;
        lt_t *x = &LT[NLT]; memset(x, 0, sizeof *x);
        if (cJSON_IsString(o)) { snprintf(x->t, 64, "%s", o->valuestring); snprintf(x->src, 64, "r2 旧记忆"); NLT++; continue; }   /* r2 格式迁移 */
        cJSON *t = cJSON_GetObjectItem(o, "t"); if (!cJSON_IsString(t)) continue;
        snprintf(x->t, 64, "%s", t->valuestring);
        cJSON *sr = cJSON_GetObjectItem(o, "src"); if (cJSON_IsString(sr)) snprintf(x->src, 64, "%s", sr->valuestring);
        x->pending = cJSON_IsTrue(cJSON_GetObjectItem(o, "pending"));
        cJSON *ts = cJSON_GetObjectItem(o, "ts"); x->ts = cJSON_IsNumber(ts) ? (int64_t)ts->valuedouble : 0;
        NLT++;
    }
    cJSON_Delete(a);
}
void ltm_reload(void) { s_lt_loaded = false; s_lt_corrupt = false; lt_load(); }
static void take_src(const char *q, char *o, size_t cap)
{
    size_t n = 0; int ch = 0;
    while (*q && ch < 18 && n + 5 < cap) { unsigned char c = (unsigned char)*q; int l = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4; memcpy(o + n, q, l); n += l; q += l; ch++; }
    o[n] = 0;
}
static bool lt_expired(const lt_t *x)
{
    return x->pending && x->ts>0 && (int64_t)time(NULL)-x->ts>30LL*86400;
}
static bool lt_add(const char *t, const char *src)
{
    for (int i=0;i<NLT;i++) if (!strcmp(LT[i].t,t)) {
        if (!lt_expired(&LT[i])) return false;
        LT[i].ts=time(NULL); take_src(src,LT[i].src,sizeof LT[i].src); lt_save(); return true;
    }
    if (NLT==20) {
        int n=NLT-1;
        while (n>=0 && !lt_expired(&LT[n])) n--;
        if (n<0) return false;
        memmove(LT+n,LT+n+1,(size_t)(NLT-n-1)*sizeof *LT); NLT--;
    }
    memmove(&LT[1], &LT[0], sizeof(lt_t) * NLT);
    memset(&LT[0], 0, sizeof LT[0]); snprintf(LT[0].t, 64, "%s", t); take_src(src, LT[0].src, sizeof LT[0].src);
    LT[0].pending = true; LT[0].ts = (int64_t)time(NULL);
    NLT++; lt_save();
    return true;
}
/* 关闭记忆后请求不带任何条目；待确认的条目也不带 */
int ltm_list(const char **out, int max) { if (!g_set.ltm_on) return 0; lt_load(); int n = 0; for (int i = 0; i < NLT && n < max; i++) if (!LT[i].pending) out[n++] = LT[i].t; return n; }
void ltm_extract(const char *q)
{
    if (!g_set.ltm_on || !q) return;
    lt_load();
    char c[4][64]; int n = ltm_rules(q, c, 4), added = 0;
    for (int i = 0; i < n; i++) added += lt_add(c[i], q);
    if (added) kui_toast("记下了一条记忆，到 对话记忆 › 长期记忆 确认");
}
static lv_obj_t *s_ll;
static void lt_draw(void);
static void lt_sw(lv_event_t *e) { g_set.ltm_on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED); kui_settings_save(); }
static void lt_del(lv_event_t *e) { int i = (int)(intptr_t)lv_event_get_user_data(e); memmove(&LT[i], &LT[i + 1], sizeof(lt_t) * (NLT - i - 1)); NLT--; lt_save(); lt_draw(); }
static void accept_memory(int idx,bool edited)
{
    lt_t x=LT[idx]; x.pending=false; x.ts=time(NULL);
    if (edited) snprintf(x.src,sizeof x.src,"手动编辑");
    bool name=!strncmp(x.t,"用户叫",9),city=!strncmp(x.t,"常在",6);
    int n=0;
    for (int i=0;i<NLT;i++) {
        if (i==idx || !strcmp(x.t,LT[i].t)) continue;
        if (!LT[i].pending && ((name && !strncmp(LT[i].t,"用户叫",9)) || (city && !strncmp(LT[i].t,"常在",6)))) continue;
        LT[n++]=LT[i];
    }
    memmove(LT+1,LT,(size_t)n*sizeof *LT);
    LT[0]=x; NLT=n+1; lt_save(); if (s_ll) lt_draw();
}
static void lt_ok(lv_event_t *e)
{
    int i=(int)(intptr_t)lv_event_get_user_data(e);
    if (i>=0 && i<NLT && !lt_expired(&LT[i])) accept_memory(i,false);
}
static int s_lt_edit;
static void lt_edit_done(const char *t,void *ud)
{
    (void)ud;
    if (!t || !*t || s_lt_edit<0 || s_lt_edit>=NLT) return;
    if (strlen(t)>=sizeof LT[0].t) {kui_toast("记忆内容过长");return;}
    snprintf(LT[s_lt_edit].t,sizeof LT[0].t,"%s",t);
    accept_memory(s_lt_edit,true);
}
static void lt_edit(lv_event_t *e) { s_lt_edit = (int)(intptr_t)lv_event_get_user_data(e); kui_keyboard_open("编辑记忆", LT[s_lt_edit].t, false, lt_edit_done, NULL); }
static void lt_draw(void)
{
    lv_obj_clean(s_ll);
    lv_obj_t *r = kui_row(s_ll, "bulb", "长期记忆", NULL, false, NULL, NULL); lv_obj_set_style_radius(r, 16, 0);
    kui_switch(r, g_set.ltm_on, lt_sw, NULL);
    lv_obj_t *gap = kui_obj(s_ll); lv_obj_set_size(gap, 10, 6);
    for (int i = 0; i < NLT; i++) {
        char sub[96]; snprintf(sub, sizeof sub, "%s来自：%s", lt_expired(&LT[i])?"已过期 · ":LT[i].pending ? "待确认 · " : "", LT[i].src[0] ? LT[i].src : "—");
        if (LT[i].pending && !lt_expired(&LT[i])) {
            int prefix=!strncmp(LT[i].t,"用户叫",9)?9:!strncmp(LT[i].t,"常在",6)?6:0;
            for (int j=0;prefix && j<NLT;j++) if (!LT[j].pending && !strncmp(LT[j].t,LT[i].t,prefix)) {
                snprintf(sub,sizeof sub,"确认将替换 · %s",LT[j].t);break;
            }
        }
        lv_obj_t *row = kui_row(s_ll, NULL, LT[i].t, NULL, false, lt_edit, (void *)(intptr_t)i);
        lv_obj_set_height(row, 46);
        lv_obj_t *sl = kui_label(row, sub, &kobi_font_r11, LT[i].pending ? T.primary : T.on_surface_var);
        lv_obj_add_flag(sl, LV_OBJ_FLAG_IGNORE_LAYOUT); lv_obj_align(sl, LV_ALIGN_BOTTOM_LEFT, 0, -4); lv_label_set_long_mode(sl, LV_LABEL_LONG_DOT); lv_obj_set_width(sl, 190);
        if (LT[i].pending && !lt_expired(&LT[i])) { lv_obj_t *ok = kui_ibtn(row, "check", 18, IB_TONAL, lt_ok, (void *)(intptr_t)i); lv_obj_set_size(ok, 32, 32); }
        lv_obj_t *d = kui_ibtn(row, "del", 18, IB_PLAIN, lt_del, (void *)(intptr_t)i); lv_obj_set_size(d, 32, 32);
    }
    if (!NLT) { lv_obj_t *l = kui_label(s_ll, "  还没有记忆。候选保留 30 天。确认新姓名或常住地后会替换旧值。", F_BODY_S, T.on_surface_var); lv_obj_set_width(l, lv_pct(100)); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); }
}
static void ltm_create(lv_obj_t *root, void *p) { (void)p; lt_load(); kui_bar(root, "长期记忆", NULL); s_ll = kui_scroll_body(root, 40); lt_draw(); }
static void ltm_destroy(void) { s_ll = NULL; }
const kui_page_def_t PAGE_LTM = {"ltm", ltm_create, ltm_destroy, false};

