/* 设置（原型 pages-settings.js）：Bento 主页 + 个性化 / AI 服务 / 网络 / 显示与声音 / 存储 / 关于 / 系统更新 */
#include "kui.h"
#include "kapi.h"
#include "cJSON.h"
#include "kobi_voice.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

extern void nav_back_cb(lv_event_t *e);

/* The phone groups these in Device / Reminders / System; Kobi lists the same
 * device-owned destinations, without Android permissions or phone preferences. */
static const char *st(const char *zh, const char *en) { return g_set.ui_lang == 1 ? en : zh; }
static void settings_open(lv_event_t *e) { nav_go((const kui_page_def_t *)lv_event_get_user_data(e), NULL, VIA_SUB); }
static void settings_link(lv_obj_t *parent, const char *icon, const char *name, const kui_page_def_t *page)
{
    kui_row(parent, icon, name, NULL, true, settings_open, (void *)page);
}

static void time_create(lv_obj_t *root, void *p);
static void time_destroy(void);
const kui_page_def_t PAGE_CLOCKSETTINGS = {"settingClock", time_create, time_destroy, false};

static void main_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, st("设置", "Settings"), NULL);
    /* The original r4.3.7 Bento: first six cards keep their order, sizes,
     * and palette. The additional destinations continue in the same scroll. */
    lv_obj_t *b = kui_obj(root);
    lv_obj_set_pos(b, 0, 40);
    lv_obj_set_size(b, KUI_W, KUI_H - 40);
    lv_obj_add_flag(b, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_set_scroll_dir(b, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(b, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_width(b, 2, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(b, T.outline_var, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(b, LV_OPA_70, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(b, 4, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_bottom(b, 12, 0);
    struct { const char *icon, *zh, *en; char color; const kui_page_def_t *page; } const cards[] = {
        {"kobi", "个性化", "Personalize", 'p', &PAGE_PERSONAL},
        {"sparkle", "AI 与语音", "AI & voice", 's', &PAGE_AISVC},
        {"globe", "网络与连接", "Network", 't', &PAGE_NETWORK},
        {"display", "显示与声音", "Display & sound", 'a', &PAGE_DISPLAY},
        {"storage", "存储空间", "Storage", 'r', &PAGE_STORAGE},
        {"info", "关于设备", "About device", 'n', &PAGE_ABOUT},
        {"clock", "时间与提醒", "Time & alerts", 's', &PAGE_CLOCKSETTINGS},
        {"sun", "天气城市", "Weather city", 'a', &PAGE_CITY},
        {"update", "固件更新", "Firmware update", 'p', &PAGE_UPDATE},
    };
    enum { LEFT = 12, GAP = 8, W = KUI_W - 2 * LEFT, CW = (W - GAP) / 2, CH = 55 };
    for (unsigned i = 0; i < sizeof cards / sizeof cards[0]; ++i) {
        int col = i % 2, row = i / 2;
        kui_bcard(b, cards[i].icon, st(cards[i].zh, cards[i].en), cards[i].color, cards[i].page,
                  LEFT + col*(CW + GAP), 6 + row*(CH + GAP), row == 4 ? W : CW, CH, true);
    }
}
const kui_page_def_t PAGE_SETTINGS = {"settings", main_create, NULL, false};

static lv_obj_t *s_time;
static void time_draw(void);
typedef struct { const char *group, *field; bool *value; } time_toggle_t;
static const time_toggle_t TIME_TOGGLES[] = {
    {"clock", "showSeconds", &g_ext.show_sec}, {"clock", "showDate", &g_ext.show_date},
    {"clock", "showWeekday", &g_ext.show_week}, {"clock", "ntp", &g_ext.ntp},
    {"notify", "dnd", &g_set.dnd}, {"notify", "dndAllowAlarm", &g_set.dnd_alarm}
};
static void time_refresh(void *ud) { (void)ud; if (s_time && !strcmp(nav_top_id(), "settingClock")) time_draw(); }
void kui_time_settings_changed(void) { if (s_time && !strcmp(nav_top_id(), "settingClock")) lv_async_call(time_refresh, NULL); }
static void time_set(const char *group, const char *j)
{
    char path[48]; snprintf(path, sizeof path, "/api/v1/settings/%s", group);
    if (kapi_internal("PATCH", path, NULL, j, NULL) != 200) {
        kui_toast(st("未能保存", "Could not save"));
        kui_time_settings_changed();
    }
}
static void time_hour(int i)
{
    if (i == 0 || i == 1) time_set("clock", i ? "{\"hourFormat\":\"12\"}" : "{\"hourFormat\":\"24\"}");
}
static void time_sw(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= (int)(sizeof TIME_TOGGLES / sizeof TIME_TOGGLES[0])) return;
    const time_toggle_t *t = &TIME_TOGGLES[i];
    char b[48]; snprintf(b, sizeof b, "{\"%s\":%s}", t->field, *t->value ? "false" : "true");
    time_set(t->group, b);
}
static void time_row(lv_obj_t *l, const char *text, int i)
{
    lv_obj_t *r = kui_row(l, NULL, text, NULL, false, NULL, NULL);
    kui_switch(r, *TIME_TOGGLES[i].value, time_sw, (void *)(intptr_t)i);
}
static void time_draw(void)
{
    int y = lv_obj_get_scroll_y(s_time);
    lv_obj_clean(s_time);
    kui_sec(s_time, st("时钟", "Clock"));
    static const char *const zh_hours[] = {"24 小时制", "12 小时制"}, *const en_hours[] = {"24-hour", "12-hour"};
    kui_seg(s_time, g_set.ui_lang == 1 ? en_hours : zh_hours, NULL, 2, g_ext.hour12, 36, time_hour);
    lv_obj_t *l = kui_list(s_time);
    time_row(l, st("显示秒", "Show seconds"), 0);
    time_row(l, st("显示日期", "Show date"), 1);
    time_row(l, st("显示星期", "Show weekday"), 2);
    time_row(l, st("网络校时", "Network time"), 3);
    kui_list_done(l);
    kui_sec(s_time, st("提醒", "Reminders"));
    l = kui_list(s_time);
    time_row(l, st("勿扰", "Do not disturb"), 4);
    time_row(l, st("勿扰时允许闹钟", "Allow alarms in DND"), 5);
    settings_link(l, "bell", st("闹钟", "Alarms"), &PAGE_ALARMS);
    kui_list_done(l);
    lv_obj_update_layout(s_time);
    lv_obj_scroll_to_y(s_time, y, LV_ANIM_OFF);
}
static void time_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, st("时间与提醒", "Time & reminders"), NULL);
    s_time = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(s_time, 12, 0);
    lv_obj_set_style_pad_row(s_time, 7, 0);
    lv_obj_set_style_pad_bottom(s_time, 12, 0);
    time_draw();
}
static void time_destroy(void) { s_time = NULL; }

/* ---------- 个性化 ---------- */
extern const kui_page_def_t PAGE_KNAME, PAGE_PERSONA, PAGE_VOICE;
static void personal_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "个性化", NULL);
    static const char *const I[] = {"kobi", "badge", "mood", "wave"}, *const N[] = {"角色外观", "角色名称", "性格与语言", "语音"};
    const kui_page_def_t *const P[] = {&PAGE_APPEARANCE, &PAGE_KNAME, &PAGE_PERSONA, &PAGE_VOICE};
    kui_bento(root, I, N, "psta", P, 4, 2, 2, false, 0, false);
    /* r3：第 5 张卡「衣柜」在下方，页面可上下滑动（首屏保持原型的 2×2） */
    kui_bcard(root, "sparkle", st("衣柜", "Wardrobe"), 'r', &PAGE_DECO, 12, 240 + 4, 296, 56, true);   /* 放在首屏之下（上滑可见），首屏与原型一致 */
    { extern const kui_page_def_t PAGE_PERSONA_CALL; kui_bcard(root, "badge", "人设与称呼", 't', &PAGE_PERSONA_CALL, 12, 240 + 4 + 64, 296, 56, true); }   /* r4.3 */
    lv_obj_add_flag(root, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(root, LV_DIR_VER); lv_obj_set_scrollbar_mode(root, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_pad_bottom(root, 12, 0);
}
const kui_page_def_t PAGE_PERSONAL = {"personal", personal_create, NULL, false};

/* One wardrobe and one effective accessory, with built-ins and synchronized hand-drawn pieces. */
#include "kobi_deco.h"
#include "kwardrobe.h"

static kobi_t *s_dk;
static lv_obj_t *s_dgrid, *s_dname, *s_dtab[4];
static uint32_t s_drev;
enum { DECO_CUSTOM_TAB = 3, DECO_CUSTOM_ID = KOBI_DECO_N + 1 };
static lv_image_dsc_t s_ddsc[KOBI_DECO_N];
static lv_obj_t *s_dt[KOBI_DECO_BASE + 1];
static int s_dids[KOBI_DECO_BASE + 1], s_dn, s_dgroup;

#define DECO_LABEL(id, zh, en) en,
static const char *const DECO_EN[] = { KOBI_DECO_CATALOG(DECO_LABEL) };
#undef DECO_LABEL

static const char *deco_label(int id)
{
    if (id <= 0 || id > KOBI_DECO_N) return st("无", "None");
    return st(KOBI_DECOS[id - 1].name, DECO_EN[id]);
}
static int deco_group(int id)
{
    if (id > KOBI_DECO_BASE + KOBI_DECO_XMAS) return 2;
    return id > KOBI_DECO_BASE ? 1 : 0;
}
static void deco_update_selection(void)
{
    int slot = kw_selected();
    const kw_item_t *item = slot == KW_NONE ? NULL : kw_item(slot);
    for (int i = 0; i < s_dn; ++i) {
        lv_obj_t *card = s_dt[i];
        bool on = item ? s_dids[i] == DECO_CUSTOM_ID + slot : g_set.deco == s_dids[i];
        lv_obj_set_style_bg_color(card, on ? T.primary_c : T.sc_high, 0);
        lv_obj_set_style_bg_color(card, on ? T.primary_c : T.sc_highest, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(card, on ? 2 : 0, 0);
        lv_obj_set_style_border_color(card, T.primary, 0);
    }
    lv_label_set_text(s_dname, item ? item->name
                      : g_set.deco ? deco_label(g_set.deco) : st("不戴装饰", "No decoration"));
}
static void deco_pick(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    if (id >= DECO_CUSTOM_ID) {
        int slot = id - DECO_CUSTOM_ID;
        if (!kapi_wardrobe_use_custom(slot, s_drev)) {
            kui_toast(st("衣柜有变化，请切换标签刷新", "Wardrobe changed; switch tabs to refresh"));
            return;
        }
        s_drev = kw_rev();
    } else {
        if (id == g_set.deco && kw_selected() == KW_NONE) return;
        if (!kapi_wardrobe_use_builtin()) { kui_toast(st("切换未保存", "Could not save")); return; }
        g_set.deco = id;
        kui_settings_save();
    }
    if (KOBI) kobi_set_deco(KOBI, -2);
    if (s_dk) {
        kobi_set_deco(s_dk, -2);
        kobi_expr(s_dk, "happy", 700);
        kobi_phys(s_dk).sy->v += .8f;
    }
    deco_update_selection();  /* Do not delete the tile that is dispatching this click. */
}
static void deco_grid(void)
{
    lv_obj_clean(s_dgrid);
    s_dn = 0;
    s_drev = kw_rev();
    if (s_dgroup == DECO_CUSTOM_TAB) {
        for (int slot = 0; slot < KW_SLOTS; ++slot) {
            const kw_item_t *it = kw_item(slot);
            if (!it) continue;
            lv_obj_t *c = kui_obj(s_dgrid);
            lv_obj_set_size(c, 79, 48);
            lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_radius(c, 14, 0);
            lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
            lv_obj_t *l = kui_label(c, it->name, &kobi_font_r11, T.on_surface);
            lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
            lv_obj_set_width(l, 68);
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_center(l);
            const int id = DECO_CUSTOM_ID + slot;
            lv_obj_add_event_cb(c, deco_pick, LV_EVENT_CLICKED, (void *)(intptr_t)id);
            s_dt[s_dn] = c;
            s_dids[s_dn++] = id;
        }
        if (!s_dn) {
            lv_obj_t *l = kui_label(s_dgrid, st("在手机衣柜同步手绘装饰", "Sync stickers from the phone"), &kobi_font_b12, T.on_surface_var);
            lv_obj_set_width(l, 160);
            lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        }
        deco_update_selection();
        return;
    }
    bool season = s_dgroup != 0;
    int first = s_dgroup == 2 ? KOBI_DECO_BASE + KOBI_DECO_XMAS + 1 : KOBI_DECO_BASE + 1;
    int end = s_dgroup == 2 ? KOBI_DECO_N : (s_dgroup == 1 ? KOBI_DECO_BASE + KOBI_DECO_XMAS : KOBI_DECO_BASE);
    for (int i = 0; i <= end; i = !i && season ? first : i + 1) {
        int w = season ? 79 : 45, h = season ? 77 : 42;
        lv_obj_t *c = kui_obj(s_dgrid);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(c, w, h);
        lv_obj_set_style_radius(c, season ? 16 : 14, 0);
        lv_obj_set_style_radius(c, season ? 12 : 10, LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        if (i == 0) {
            if (!season) {
                lv_obj_t *l = kui_label(c, deco_label(0), &kobi_font_b13, T.on_surface_var);
                lv_obj_center(l);
            } else {
                lv_obj_t *l = kui_label(c, "—", &kobi_font_b20, T.on_surface_var);
                lv_obj_align(l, LV_ALIGN_CENTER, 0, -9);
            }
        } else {
            const kobi_deco_t *d = &KOBI_DECOS[i - 1];
            lv_image_dsc_t *ds = &s_ddsc[i - 1];
            *ds = (lv_image_dsc_t){ .header = {
                .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565A8,
                .w = d->w, .h = d->h, .stride = d->w * 2 },
                .data = d->map, .data_size = d->w * d->h * 3 };
            lv_obj_t *im = lv_image_create(c);
            lv_image_set_src(im, ds);
            int big = d->w > d->h ? d->w : d->h;
            lv_image_set_scale(im, (uint32_t)(256 * (season ? 40 : 34) / big));
            lv_image_set_inner_align(im, LV_IMAGE_ALIGN_CENTER);
            lv_obj_set_size(im, w, season ? 53 : h);
            lv_obj_align(im, LV_ALIGN_TOP_MID, 0, season ? 2 : 0);
            lv_obj_remove_flag(im, LV_OBJ_FLAG_CLICKABLE);
        }
        if (season) {
            lv_obj_t *label = kui_label(c, deco_label(i), &kobi_font_r11, T.on_surface);
            lv_obj_align(label, LV_ALIGN_BOTTOM_MID, 0, -7);
        }
        lv_obj_add_event_cb(c, deco_pick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_dt[s_dn] = c;
        s_dids[s_dn++] = i;
    }
    deco_update_selection();
}
static void deco_tabs(void)
{
    for (int i = 0; i < 4; ++i) {
        lv_obj_t *b = s_dtab[i];
        bool on = i == s_dgroup;
        lv_obj_set_style_bg_opa(b, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(b, T.primary_c, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(b, 0), on ? T.on_primary_c : T.on_surface_var, 0);
    }
}
static void deco_tab_pick(lv_event_t *e)
{
    int group = (int)(intptr_t)lv_event_get_user_data(e);
    if (group == s_dgroup && s_drev == kw_rev()) return;
    s_dgroup = group;
    deco_tabs();
    deco_grid();
}
static void deco_create(lv_obj_t *root, void *p)
{
    (void)p;
    lv_obj_t *right;
    kui_bar(root, st("衣柜", "Wardrobe"), &right);
    lv_obj_set_style_pad_column(right, 1, 0);
    const char *const tabs[] = {st("日常", "Daily"), st("圣诞", "Xmas"), st("万圣", "Spooky"), st("手绘", "Made")};
    for (int i = 0; i < 4; ++i) {
        s_dtab[i] = kui_btn(right, NULL, tabs[i], BTN_TEXT, deco_tab_pick, (void *)(intptr_t)i);
        lv_obj_set_style_pad_hor(s_dtab[i], 2, 0);
        lv_obj_set_size(s_dtab[i], 44, 32);
    }
    lv_obj_t *pv = kui_obj(root);
    lv_obj_set_pos(pv, 8, 44);
    lv_obj_set_size(pv, 112, 186);
    lv_obj_set_style_radius(pv, 24, 0);
    lv_obj_set_style_bg_color(pv, T.desk_bg, 0);
    lv_obj_set_style_bg_opa(pv, LV_OPA_COVER, 0);
    s_dk = kobi_create(pv, 104);
    if (s_dk) {
        kobi_set_pos(s_dk, 56, 90, 1);
        kobi_set_shape(s_dk, kobi_shape_for_setting(g_set.shape));
    }
    s_dname = kui_label(pv, "", &kobi_font_b12, T.on_surface);
    lv_obj_set_width(s_dname, 102);
    lv_label_set_long_mode(s_dname, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_dname, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_dname, LV_ALIGN_BOTTOM_MID, 0, -10);
    s_dgrid = kui_obj(root);
    lv_obj_set_pos(s_dgrid, 136, 44);
    lv_obj_set_size(s_dgrid, 170, 188);
    lv_obj_set_flex_flow(s_dgrid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(s_dgrid, 11, 0);
    lv_obj_set_style_pad_row(s_dgrid, 6, 0);
    s_dgroup = kw_selected() == KW_NONE ? deco_group(g_set.deco) : DECO_CUSTOM_TAB;
    deco_tabs();
    deco_grid();
}
static void deco_destroy(void)
{
    if (s_dk) kobi_destroy(s_dk);
    s_dk = NULL;
    s_dgrid = s_dname = NULL;
    s_dn = 0;
}
const kui_page_def_t PAGE_DECO = {"deco", deco_create, deco_destroy, false};

/* 角色外观：六种皮肤 */
static const char *SKIN_NAMES[] = {"Bloub", "卵石", "云朵", "软方", "胶囊", "水滴"};
static kobi_t *s_prev_k;
static lv_obj_t *s_skin_grid;
static lv_obj_t *skin_buttons[6], *skin_labels[6];
static void skin_mark(int index, bool on)
{
    if ((unsigned)index >= 6 || !skin_buttons[index]) return;
    lv_obj_set_style_radius(skin_buttons[index], on ? 16 : 14, 0);
    lv_obj_set_style_bg_color(skin_buttons[index], on ? T.primary_c : T.sc_low, 0);
    lv_obj_set_style_text_color(skin_labels[index], on ? T.on_primary_c : T.on_surface, 0);
}
static void skin_cb(lv_event_t *e)
{
    int prev = g_set.shape, next = (int)(intptr_t)lv_event_get_user_data(e);
    if (prev == next || (unsigned)next >= 6) return;
    g_set.shape = next;
    kui_settings_save();
    kobi_set_shape(s_prev_k, kobi_shape_for_setting(g_set.shape));
    if (KOBI) kobi_set_shape(KOBI, kobi_shape_for_setting(g_set.shape));
    skin_mark(prev, false);
    skin_mark(next, true);
}
static kobi_t *s_mini[6];
static void mini_free(void) { for (int i = 0; i < 6; i++) { kobi_destroy(s_mini[i]); s_mini[i] = NULL; } }
static void skin_draw(void)
{
    mini_free();
    lv_obj_clean(s_skin_grid);
    for (int i = 0; i < 6; i++) {
        bool on = g_set.shape == i;
        lv_obj_t *b = kui_obj(s_skin_grid);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(b, 84, 58);
        skin_buttons[i] = b;
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_t *l = kui_label(b, SKIN_NAMES[i], &kobi_font_b12, on ? T.on_primary_c : T.on_surface);
        skin_labels[i] = l;
        skin_mark(i, on);
        lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -6);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        s_mini[i] = kobi_create_static(b, 36, kobi_shape_for_setting(i), 42, 21);   /* 与原型一致：格子里画该形状的实心小样 */
        lv_obj_add_event_cb(b, skin_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
}
static void appear_deco(lv_event_t *e) { (void)e; nav_go(&PAGE_DECO, NULL, VIA_SUB); }
static void appear_create(lv_obj_t *root, void *p)
{
    (void)p;
    lv_obj_t *right;
    kui_bar(root, st("角色外观", "Appearance"), &right);
    lv_obj_t *decor = kui_btn(right, NULL, st("衣柜", "Wardrobe"), BTN_PTONAL, appear_deco, NULL);
    lv_obj_set_size(decor, 72, 32);
    s_prev_k = kobi_create(root, 126);
    kobi_set_pos(s_prev_k, 70, 128, 1);
    kobi_set_shape(s_prev_k, kobi_shape_for_setting(g_set.shape));
    s_skin_grid = kui_obj(root);
    lv_obj_set_pos(s_skin_grid, 136, 42); lv_obj_set_size(s_skin_grid, 176, 192);
    lv_obj_set_flex_flow(s_skin_grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(s_skin_grid, 6, 0); lv_obj_set_style_pad_row(s_skin_grid, 7, 0);
    skin_draw();
}
static void appear_destroy(void) { mini_free(); kobi_destroy(s_prev_k); s_prev_k = NULL; s_skin_grid = NULL; memset(skin_buttons, 0, sizeof skin_buttons); memset(skin_labels, 0, sizeof skin_labels); }
const kui_page_def_t PAGE_APPEARANCE = {"appearance", appear_create, appear_destroy, false};

/* 角色名称（原型：名称框 + 「保存」按钮；改名后按钮才可用，点保存才写入设置） */
static lv_obj_t *s_name_l, *s_name_save; static kobi_t *s_nk; static char s_name_pend[24];
static void name_save_state(void)
{
    if (!s_name_save) return;
    bool dirty = s_name_pend[0] && strcmp(s_name_pend, g_set.kobi_name);
    if (dirty) lv_obj_remove_state(s_name_save, LV_STATE_DISABLED); else lv_obj_add_state(s_name_save, LV_STATE_DISABLED);
}
static void name_done(const char *t, void *ud)
{
    (void)ud;
    if (!t || !*t) return;
    snprintf(s_name_pend, sizeof s_name_pend, "%s", t);
    if (s_name_l) lv_label_set_text(s_name_l, s_name_pend);
    name_save_state();
}
static void name_save(lv_event_t *e)
{
    (void)e;
    if (!s_name_pend[0]) return;
    snprintf(g_set.kobi_name, sizeof g_set.kobi_name, "%s", s_name_pend);
    kui_settings_save();
    kui_toast("已保存");
    if (s_nk) kobi_emote(s_nk, "happy", 1200);
    name_save_state();
}
static void name_edit(lv_event_t *e) { (void)e; kui_keyboard_open("角色名称", s_name_pend[0] ? s_name_pend : g_set.kobi_name, false, name_done, NULL); }
static void kname_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "角色名称", NULL);
    snprintf(s_name_pend, sizeof s_name_pend, "%s", g_set.kobi_name);
    s_nk = kobi_create(root, 126);
    kobi_set_pos(s_nk, 70, 128, 1);
    lv_obj_t *f = kui_obj(root);
    lv_obj_add_flag(f, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(f, 136, 70); lv_obj_set_size(f, 170, 42);
    lv_obj_set_style_radius(f, 12, 0); lv_obj_set_style_bg_color(f, T.sc_high, 0); lv_obj_set_style_bg_opa(f, LV_OPA_COVER, 0);
    lv_obj_t *cap = kui_label(f, "名称", &kobi_font_b10, T.on_surface_var); lv_obj_set_pos(cap, 12, 3);
    s_name_l = kui_label(f, g_set.kobi_name, F_TITLE_L, T.on_surface); lv_obj_set_pos(s_name_l, 12, 16);
    lv_obj_t *pen = kui_icon(f, "edit", 16, T.on_surface_var); lv_obj_align(pen, LV_ALIGN_RIGHT_MID, -10, 0);
    lv_obj_add_event_cb(f, name_edit, LV_EVENT_CLICKED, NULL);
    s_name_save = kui_btn(root, NULL, "保存", BTN_FILLED, name_save, NULL);
    lv_obj_set_pos(s_name_save, 136, 122); lv_obj_set_size(s_name_save, 170, 34);
    name_save_state();
}
static void kname_destroy(void) { kobi_destroy(s_nk); s_nk = NULL; s_name_l = NULL; s_name_save = NULL; }
const kui_page_def_t PAGE_KNAME = {"kname", kname_create, kname_destroy, false};

/* 连接式按钮组 */
typedef void (*grp_cb_t)(int idx);
typedef struct { grp_cb_t cb; int idx; lv_obj_t *row; const char *const *labels; int n; int sel; } grp_t;
static void grp_draw(grp_t *g);
static void grp_click(lv_event_t *e)
{
    lv_obj_t *b = lv_event_get_current_target(e);
    grp_t *g = (grp_t *)lv_event_get_user_data(e);
    g->sel = (int)lv_obj_get_index(b);
    g->cb(g->sel);
    grp_draw(g);
}
static void grp_draw(grp_t *g)
{
    lv_obj_clean(g->row);
    for (int i = 0; i < g->n; i++) {
        bool on = i == g->sel;
        lv_obj_t *b = kui_obj(g->row);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_height(b, 34); lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_radius(b, on ? 17 : 6, 0);
        lv_obj_set_style_bg_color(b, on ? T.primary : T.sc_high, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        char txt[48]; snprintf(txt, sizeof txt, on ? "✓ %s" : "%s", g->labels[i]);
        lv_obj_t *l = kui_label(b, on ? g->labels[i] : g->labels[i], &kobi_font_b12, on ? T.on_primary : T.on_surface);
        lv_obj_center(l);
        lv_obj_add_event_cb(b, grp_click, LV_EVENT_CLICKED, g);
    }
}
static grp_t *mk_group(lv_obj_t *parent, const char *const *labels, int n, int sel, grp_cb_t cb)
{
    grp_t *g = (grp_t *)lv_malloc(sizeof(grp_t));
    g->cb = cb; g->labels = labels; g->n = n; g->sel = sel;
    g->row = kui_obj(parent);
    lv_obj_set_size(g->row, lv_pct(100), 34);
    lv_obj_set_flex_flow(g->row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(g->row, 2, 0);
    grp_draw(g);
    return g;
}
static grp_t *s_g1, *s_g2;
static void sec_label(lv_obj_t *parent, const char *t)
{
    lv_obj_t *l = kui_label(parent, t, &kobi_font_b12, T.primary);
    lv_obj_set_style_pad_left(l, 10, 0); lv_obj_set_style_pad_top(l, 6, 0);
}
static const char *const PERS[] = {"温柔", "活泼", "平静", "调皮"};
static const char *const LANGS[] = {"简体中文", "English", "自动"};
static lv_obj_t *s_pg;
static void pers_draw(void);
static void pers_click(lv_event_t *e) { g_set.personality = (int)(intptr_t)lv_event_get_user_data(e); kui_settings_save(); pers_draw(); }
static void pers_draw(void)
{
    /* 原型：两列网格，高 40；选中 = 主色 + ✓ + 圆角 14，未选中 = sc-high + 圆角 20 */
    lv_obj_clean(s_pg);
    for (int i = 0; i < 4; i++) {
        bool on = g_set.personality == i;
        lv_obj_t *b = kui_obj(s_pg);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(b, 145, 40);
        lv_obj_set_style_radius(b, on ? 14 : 20, 0); lv_obj_set_style_radius(b, 9, LV_STATE_PRESSED);
        lv_color_t bg = on ? T.primary : T.sc_high, fg = on ? T.on_primary : T.on_surface;
        lv_obj_set_style_bg_color(b, bg, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(b, lv_color_mix(fg, bg, 31), LV_STATE_PRESSED);
        lv_obj_set_style_transition(b, kui_tr_fast(), 0); lv_obj_set_style_transition(b, kui_tr_fast(), LV_STATE_PRESSED);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(b, 6, 0);
        if (on) kui_icon(b, "check", 16, fg);
        kui_label(b, PERS[i], &kobi_font_b13, fg);
        lv_obj_add_event_cb(b, pers_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
}
static void lang_cb(int i) { g_set.lang = i; kui_settings_save(); }   /* AI 回复语言（进入系统提示） */
static void persona_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "性格与语言", NULL);
    lv_obj_t *b = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(b, 0, 0); lv_obj_set_style_pad_row(b, 0, 0);
    lv_obj_t *s1 = kui_sec(b, "性格"); lv_obj_set_style_pad_left(s1, 20, 0);
    s_pg = kui_obj(b); lv_obj_set_size(s_pg, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(s_pg, 12, 0);
    lv_obj_set_flex_flow(s_pg, LV_FLEX_FLOW_ROW_WRAP); lv_obj_set_style_pad_row(s_pg, 6, 0); lv_obj_set_style_pad_column(s_pg, 6, 0);
    pers_draw();
    lv_obj_t *s2 = kui_sec(b, "语言"); lv_obj_set_style_pad_left(s2, 20, 0); lv_obj_set_style_margin_top(s2, 6, 0);
    lv_obj_t *w = kui_obj(b); lv_obj_set_size(w, lv_pct(100), LV_SIZE_CONTENT); lv_obj_set_style_pad_hor(w, 12, 0);
    kui_seg(w, LANGS, NULL, 3, g_set.lang, 40, lang_cb);
}
static void persona_destroy(void) { s_pg = NULL; }
const kui_page_def_t PAGE_PERSONA = {"persona", persona_create, persona_destroy, false};

/* ---------- 网络与连接 ---------- */
static void network_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "网络与连接", NULL);
    static const char *const I[] = {"wifi", "bt"}, *const N[] = {"Wi-Fi", "蓝牙"};
    const kui_page_def_t *const P[] = {&PAGE_WIFI, &PAGE_BT};
    kui_bento(root, I, N, "ts", P, 2, 2, 1, false, 96, true);
}
const kui_page_def_t PAGE_NETWORK = {"network", network_create, NULL, false};

/* Wi-Fi：真实扫描 / 连接 / 保存 */
static lv_obj_t *s_wl; static hal_ap_t s_aps[20]; static int s_naps; static bool s_scanning;
static char s_conn_ssid[33];
static void wifi_draw(void);
static void scan_got(const hal_ap_t *aps, int n, void *ud)
{
    (void)ud;
    s_scanning = false;
    s_naps = (!aps || n <= 0) ? 0 : n > 20 ? 20 : n;
    if (s_naps) memcpy(s_aps, aps, sizeof(hal_ap_t) * s_naps);
    if (s_wl) wifi_draw();
}
static void conn_got(bool ok, const char *msg, void *ud)
{
    (void)ud;
    kui_toast(ok ? "已连接" : (msg && *msg ? msg : "连接失败"));
    if (s_wl) wifi_draw();
}
static void pass_done(const char *t, void *ud)
{
    (void)ud;
    if (!t) return;
    kui_toast("正在连接…");
    hal_wifi_connect_async(s_conn_ssid, t, conn_got, NULL);
}
static void ap_click(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    snprintf(s_conn_ssid, sizeof s_conn_ssid, "%s", s_aps[i].ssid);
    if (s_aps[i].secure) kui_keyboard_open(s_aps[i].ssid, "", true, pass_done, NULL);
    else { kui_toast("正在连接…"); hal_wifi_connect_async(s_conn_ssid, "", conn_got, NULL); }
}
static void wifi_sw(lv_event_t *e)
{
    g_set.wifi_on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    hal_wifi_enable(g_set.wifi_on); kui_settings_save();
    if (g_set.wifi_on) { s_scanning = true; hal_wifi_scan_async(scan_got, NULL); }
    wifi_draw();
}
static void wifi_scan(lv_event_t *e) { (void)e; if (!g_set.wifi_on || s_scanning) return; s_scanning = true; hal_wifi_scan_async(scan_got, NULL); wifi_draw(); }
static void forget_do(int i, void *ud) { (void)ud; if (i != 1) return; char s[33]; hal_wifi_state(s, sizeof s); hal_wifi_forget(s); kui_toast("已忽略此网络"); if (s_wl) wifi_draw(); }
static void forget_cb(lv_event_t *e)
{
    (void)e;
    static const char *const L[] = {"取消", "忽略此网络"}; static const btn_style_t S[] = {BTN_TEXT, BTN_DANGER};
    char s[33] = {0}; hal_wifi_state(s, sizeof s);
    kui_dialog_show(kui_dialog(s, "断开并忘记此网络的密码？", L, S, 2, forget_do, NULL));
}
static void wifi_saved_cb(lv_event_t *e) { (void)e; nav_go(&PAGE_WIFI_SAVED, NULL, VIA_SUB); }
static void wifi_draw(void)
{
    lv_obj_clean(s_wl);
    lv_obj_t *r = kui_row(s_wl, NULL, "Wi-Fi", NULL, false, NULL, NULL);
    lv_obj_set_style_radius(r, 16, 0);
    lv_obj_set_style_text_font(lv_obj_get_child(r, 0), &kobi_font_b12, 0);   /* r3.2：原型 t-title-s 12.5px/600 */
    kui_switch(r, g_set.wifi_on, wifi_sw, NULL);
    if (!g_set.wifi_on) return;
    char ss[33] = {0};
    hal_wifi_state_t st = hal_wifi_state(ss, sizeof ss);
    if (st == HAL_WIFI_CONNECTED || st == HAL_WIFI_CONNECTING) {
        /* 原型：主色卡片，两行（网络名粗体 / 状态），右侧箭头；点按可忽略此网络 */
        lv_obj_t *c = kui_obj(s_wl);
        lv_obj_set_size(c, lv_pct(100), 44); lv_obj_set_style_margin_top(c, 12, 0);
        lv_obj_set_style_bg_color(c, T.primary_c, 0); lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0); lv_obj_set_style_radius(c, 16, 0);
        lv_obj_set_style_pad_hor(c, 10, 0);
        lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(c, 10, 0);
        kui_icon(c, "wifi", 20, T.on_primary_c);
        lv_obj_t *col = kui_obj(c); lv_obj_set_flex_grow(col, 1); lv_obj_set_height(col, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_t *nm = kui_label(col, ss, &kobi_font_b12, T.on_primary_c); lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT); lv_obj_set_width(nm, lv_pct(100));
        lv_obj_t *sl = kui_label(col, st == HAL_WIFI_CONNECTED ? "已连接" : "连接中…", &kobi_font_r11, T.on_primary_c); lv_obj_set_style_text_opa(sl, 210, 0);
        kui_icon(c, "chev", 18, T.on_primary_c);
        if (st == HAL_WIFI_CONNECTED) { lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_event_cb(c, forget_cb, LV_EVENT_CLICKED, NULL); }
    }
    /* r3.2：原型「可用网络」11px/600，文字距上一卡片 22、列表首行距标题顶 19 */
    lv_obj_t *h = kui_obj(s_wl); lv_obj_set_size(h, lv_pct(100), 27); lv_obj_set_style_margin_top(h, 10, 0);
    lv_obj_t *hl = kui_label(h, "可用网络", &kobi_font_b11, T.primary); lv_obj_align(hl, LV_ALIGN_TOP_LEFT, 10, 10);
    lv_obj_t *hr = kui_label(h, s_scanning ? "正在扫描…" : "", &kobi_font_r11, T.on_surface_var); lv_obj_align(hr, LV_ALIGN_TOP_RIGHT, -10, 10);
    for (int i = 0; i < s_naps; i++) {
        if (!strcmp(s_aps[i].ssid, ss)) continue;
        lv_obj_t *row = kui_row(s_wl, "wifi", s_aps[i].ssid, NULL, false, ap_click, (void *)(intptr_t)i);   /* r3.2：与原型一致不另标频段 */
        if (s_aps[i].secure) kui_icon(row, "lock", 14, T.on_surface_var);
    }
    if (!s_naps && !s_scanning) kui_label(s_wl, "  未发现网络，点右上角重新扫描", F_BODY_S, T.on_surface_var);
    /* 15：已保存的网络（最多 5 个，新网络连通后才写入），可按 SSID 逐个删除 */
    char sv[5][33]; int ns = hal_wifi_saved(sv, 5);
    if (ns > 0) { char v[16]; snprintf(v, sizeof v, "%d 个", ns); lv_obj_t *sr = kui_row(s_wl, "save", "已保存的网络", v, true, wifi_saved_cb, NULL); lv_obj_set_style_margin_top(sr, 8, 0); }
}
static void wifi_create(lv_obj_t *root, void *p)
{
    (void)p;
    lv_obj_t *right;
    kui_bar(root, "Wi-Fi", &right);
    kui_ibtn(right, "refresh", 20, IB_PLAIN, wifi_scan, NULL);
    s_wl = kui_scroll_body(root, 40);
    if (g_set.wifi_on && !s_naps) { s_scanning = true; hal_wifi_scan_async(scan_got, NULL); }
    wifi_draw();
}
static void wifi_destroy(void) { s_wl = NULL; }
const kui_page_def_t PAGE_WIFI = {"wifi", wifi_create, wifi_destroy, false};

/* 蓝牙（原型：开关 / 已配对（可取消配对）/ 可用设备（点按配对，显示配对码）/ 刷新）。
 * 真机：NimBLE 扫描 + 配对绑定（数字比较时显示配对码）；ESP32-C5 只有 BLE，没有经典蓝牙音频。已配对列表存 /data/bt_paired.json。 */
typedef struct { char name[32]; char addr[18]; uint8_t type; } btp_t;
static btp_t s_paired[8]; static int s_npaired = -1;
static lv_obj_t *s_bl; static hal_ble_dev_t s_devs[24]; static int s_ndev; static bool s_bscan; static char s_pairing[18];
static void bt_draw(void);
static void paired_save(void);
static void paired_load(void)
{
    if (s_npaired >= 0) return;
    s_npaired = 0;
    char *buf = kui_load_file("bt_paired.json", 8192, NULL);
    if (buf) {
        cJSON *a = cJSON_Parse(buf), *o; free(buf);
        cJSON_ArrayForEach(o, a) {
            if (s_npaired >= 8) break;
            cJSON *nm = cJSON_GetObjectItem(o, "n"), *ad = cJSON_GetObjectItem(o, "a"), *ty = cJSON_GetObjectItem(o, "t");
            if (!cJSON_IsString(ad)) continue;
            btp_t *b = &s_paired[s_npaired++];
            snprintf(b->name, sizeof b->name, "%s", cJSON_IsString(nm) ? nm->valuestring : "");
            snprintf(b->addr, sizeof b->addr, "%s", ad->valuestring); b->type = cJSON_IsNumber(ty) ? (uint8_t)ty->valueint : 0;
        }
        cJSON_Delete(a);
    }
    /* 10：按真实绑定恢复列表（NimBLE 绑定已持久化）；蓝牙未就绪时保持文件里的列表 */
    char bonds[8][18]; int nb = hal_ble_bonded(bonds, 8);
    if (nb >= 0) {
        bt_entry_t l[8]; for (int i = 0; i < s_npaired; i++) { memset(&l[i], 0, sizeof l[i]); snprintf(l[i].name, 32, "%s", s_paired[i].name); snprintf(l[i].addr, 18, "%s", s_paired[i].addr); l[i].type = s_paired[i].type; }
        int n = bt_reconcile(l, s_npaired, 8, (const char (*)[18])bonds, nb);
        bool changed = n != s_npaired;
        for (int i = 0; i < n; i++) { if (i >= s_npaired || strcmp(s_paired[i].addr, l[i].addr)) changed = true; snprintf(s_paired[i].name, 32, "%s", l[i].name); snprintf(s_paired[i].addr, 18, "%s", l[i].addr); s_paired[i].type = l[i].type; }
        s_npaired = n;
        if (changed) paired_save();
    }
}
static void paired_save(void)
{
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < s_npaired; i++) { cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "n", s_paired[i].name); cJSON_AddStringToObject(o, "a", s_paired[i].addr); cJSON_AddNumberToObject(o, "t", s_paired[i].type); cJSON_AddItemToArray(a, o); }
    char *t = cJSON_PrintUnformatted(a); cJSON_Delete(a);
    kui_save_file("bt_paired.json", t);
    free(t);
}
static bool is_paired(const char *addr) { for (int i = 0; i < s_npaired; i++) if (!strcmp(s_paired[i].addr, addr)) return true; return false; }
static const char *dev_icon(const char *n)
{
    if (strstr(n, "Buds") || strstr(n, "耳机") || strstr(n, "Head")) return "head";
    if (strstr(n, "音箱") || strstr(n, "Speaker")) return "speaker";
    if (strstr(n, "Band") || strstr(n, "Watch") || strstr(n, "手环") || strstr(n, "表")) return "watch";
    if (strstr(n, "手机") || strstr(n, "Phone") || strstr(n, "iPhone")) return "phone";
    return "bt";
}
static void ble_got(const hal_ble_dev_t *d, int n, bool done, void *ud)
{
    (void)ud;
    s_ndev = n > 24 ? 24 : n; memcpy(s_devs, d, sizeof(hal_ble_dev_t) * s_ndev);
    s_bscan = !done;
    if (s_bl) bt_draw();
}
static void bt_start_scan(void) { if (!g_set.bt_on) return; s_bscan = true; s_ndev = 0; hal_ble_scan_async(6, ble_got, NULL); }
static void bt_sw(lv_event_t *e)
{
    g_set.bt_on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    hal_ble_enable(g_set.bt_on); kui_settings_save();
    if (g_set.bt_on) bt_start_scan();
    bt_draw();
}
static void bt_scan(lv_event_t *e) { (void)e; bt_start_scan(); bt_draw(); }
static hal_ble_dev_t s_pd;
static void pair_done(bool ok, const char *msg, void *ud)
{
    (void)ud;
    s_pairing[0] = 0;
    if (ok && !is_paired(s_pd.addr) && s_npaired < 8) {
        btp_t *b = &s_paired[s_npaired++];
        snprintf(b->name, sizeof b->name, "%s", s_pd.name[0] ? s_pd.name : s_pd.addr); snprintf(b->addr, sizeof b->addr, "%s", s_pd.addr); b->type = s_pd.addr_type;
        paired_save();
    } else if (!ok) kui_toast(msg && *msg ? msg : "配对失败");
    if (s_bl) bt_draw();
}
static void pk_choice(int i, void *ud) { (void)ud; hal_ble_passkey_reply(i == 1); }
static void pk_show(uint32_t code, void *ud)
{
    (void)ud;
    char t[48], c[24]; snprintf(t, sizeof t, "与「%s」配对？", s_pd.name[0] ? s_pd.name : s_pd.addr); snprintf(c, sizeof c, "配对码 %06u", (unsigned)code);
    static const char *const L[] = {"取消", "配对"}; static const btn_style_t S[] = {BTN_TEXT, BTN_PTONAL};
    kui_dialog_show(kui_dialog(t, c, L, S, 2, pk_choice, NULL));
}
static void pair_go(int i, void *ud)
{
    (void)ud;
    if (i != 1) return;
    snprintf(s_pairing, sizeof s_pairing, "%s", s_pd.addr);
    bt_draw();
    hal_ble_pair_async(s_pd.addr, s_pd.addr_type, pk_show, pair_done, NULL);
}
static void bt_dev(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_ndev || s_pairing[0]) return;
    s_pd = s_devs[i];
    char t[48]; snprintf(t, sizeof t, "与「%s」配对？", s_pd.name[0] ? s_pd.name : s_pd.addr);
    static const char *const L[] = {"取消", "配对"}; static const btn_style_t S[] = {BTN_TEXT, BTN_PTONAL};
    kui_dialog_show(kui_dialog(t, "如对方显示配对码，请确认两边一致。", L, S, 2, pair_go, NULL));
}
static int s_unp;
static void unpair_yes(bool y, void *ud)
{
    (void)ud;
    if (!y || s_unp >= s_npaired) return;
    hal_ble_unpair(s_paired[s_unp].addr, s_paired[s_unp].type);
    memmove(&s_paired[s_unp], &s_paired[s_unp + 1], sizeof(btp_t) * (s_npaired - s_unp - 1)); s_npaired--;
    paired_save(); bt_draw();
}
static void bt_unpair(lv_event_t *e)
{
    s_unp = (int)(intptr_t)lv_event_get_user_data(e);
    char t[64]; snprintf(t, sizeof t, "取消与「%s」的配对？", s_paired[s_unp].name);
    kui_confirm(t, "", "取消配对", true, unpair_yes, NULL);
}
static void bt_draw(void)
{
    if (!s_bl) return;
    lv_obj_clean(s_bl);
    lv_obj_t *l0 = kui_list(s_bl);
    lv_obj_t *r = kui_row(l0, NULL, "蓝牙", NULL, false, NULL, NULL);
    lv_obj_set_style_text_font(lv_obj_get_child(r, 0), &kobi_font_b12, 0);
    kui_switch(r, g_set.bt_on, bt_sw, NULL);
    kui_list_done(l0);
    lv_obj_set_style_margin_bottom(l0, 14, 0);   /* r3.2：原型开关行与分区标题间距 14 */
    if (!g_set.bt_on) return;
    if (s_npaired > 0) {
        kui_sec(s_bl, "已配对");
        lv_obj_t *l1 = kui_list(s_bl);
        for (int i = 0; i < s_npaired; i++) {
            lv_obj_t *pr = kui_row(l1, dev_icon(s_paired[i].name), s_paired[i].name, NULL, false, NULL, NULL);
            lv_obj_t *x = kui_ibtn(pr, "close", 18, IB_PLAIN, bt_unpair, (void *)(intptr_t)i); lv_obj_set_size(x, 32, 32);
        }
        kui_list_done(l1);
        lv_obj_set_style_margin_bottom(l1, 4, 0);
    }
    lv_obj_t *h = kui_obj(s_bl); lv_obj_set_size(h, lv_pct(100), 37);   /* r3.2：原型「可用设备」标题区高约 41（含间距），文字距顶 16 */
    lv_obj_t *hl = kui_label(h, "可用设备", &kobi_font_b11, T.primary); lv_obj_align(hl, LV_ALIGN_TOP_LEFT, 10, 18);
    lv_obj_t *hr = kui_label(h, "BLE", &kobi_font_r11, T.on_surface_var); lv_obj_align(hr, LV_ALIGN_TOP_RIGHT, -10, 18); lv_obj_set_style_text_opa(hr, 178, 0);
    lv_obj_t *l2 = kui_list(s_bl);
    for (int i = 0; i < s_ndev; i++) {
        if (is_paired(s_devs[i].addr)) continue;
        const char *nm = s_devs[i].name[0] ? s_devs[i].name : s_devs[i].addr;
        lv_obj_t *dr = kui_row(l2, dev_icon(nm), nm, NULL, false, bt_dev, (void *)(intptr_t)i);
        if (!strcmp(s_pairing, s_devs[i].addr)) kui_icon(dr, "refresh", 16, T.primary);
    }
    if (s_bscan) {
        lv_obj_t *sr = kui_row(l2, NULL, "", NULL, false, NULL, NULL);
        lv_obj_set_flex_align(sr, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_delete(lv_obj_get_child(sr, 0));
        kui_icon(sr, "refresh", 18, T.on_surface_var);
    }
    kui_list_done(l2);
}
static void bt_create(lv_obj_t *root, void *p)
{
    (void)p;
    paired_load();
    lv_obj_t *right;
    kui_bar(root, "蓝牙", &right);
    kui_ibtn(right, "refresh", 20, IB_PLAIN, bt_scan, NULL);
    s_bl = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_row(s_bl, 0, 0);
    if (g_set.bt_on) bt_start_scan();
    bt_draw();
}
static void bt_destroy(void) { s_bl = NULL; }
const kui_page_def_t PAGE_BT = {"bt", bt_create, bt_destroy, false};

/* ---------- 显示与声音 ---------- */
static void d_bright(lv_event_t *e)
{
    int v = kui_slider_get(lv_event_get_target(e)); g_set.brightness = v < 8 ? 8 : v;
    hal_backlight_set(g_set.brightness);
    if (lv_event_get_code(e) == LV_EVENT_READY) kui_settings_save();
}
static void d_vol(lv_event_t *e)
{
    g_set.volume = kui_slider_get(lv_event_get_target(e)); hal_volume_set(g_set.volume);
    if (lv_event_get_code(e) == LV_EVENT_READY) { kui_settings_save(); hal_beep(); }
}
static const char *const THEMES[] = {"浅色", "深色"};
static const char *const THEME_IC[] = {"sun", "moon"};
static void theme_cb(int i) { kui_set_theme(i == 1); }
static void pw_open(lv_event_t *e) { nav_go((const kui_page_def_t *)lv_event_get_user_data(e), NULL, VIA_SUB); }
static void display_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "显示与声音", NULL);
    lv_obj_t *b = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(b, 14, 0);
    lv_obj_set_style_pad_row(b, 6, 0);
    lv_obj_t *l1 = kui_label(b, "亮度", &kobi_font_b11, T.on_surface_var); lv_obj_set_style_pad_left(l1, 2, 0); lv_obj_set_style_pad_top(l1, 2, 0);
    lv_obj_t *s1 = kui_slider(b, 292, g_set.brightness, "bright", d_bright, NULL); lv_obj_set_height(s1, 34);
    lv_obj_t *l2 = kui_label(b, "媒体音量", &kobi_font_b11, T.on_surface_var); lv_obj_set_style_pad_left(l2, 2, 0); lv_obj_set_style_pad_top(l2, 4, 0);
    lv_obj_t *s2 = kui_slider(b, 292, g_set.volume, "vol", d_vol, NULL); lv_obj_set_height(s2, 34);
    lv_obj_t *l3 = kui_label(b, "主题", &kobi_font_b11, T.on_surface_var); lv_obj_set_style_pad_left(l3, 2, 0); lv_obj_set_style_pad_top(l3, 5, 0);
    lv_obj_t *sg = kui_seg(b, THEMES, THEME_IC, 2, g_set.theme, 34, theme_cb);
    /* r3.2：量尺校正（原型滑条与分段按钮低 1px、「主题」高 1px） */
    lv_obj_set_style_translate_y(s1, 1, 0); lv_obj_set_style_translate_y(s2, 1, 0); lv_obj_set_style_translate_y(l3, -1, 0);
    if (sg) lv_obj_set_style_translate_y(sg, 1, 0);
    /* r4.3：息屏与夜间（首屏之下，上滑可见；首屏与原型一致） */
    { extern const kui_page_def_t PAGE_POWER; lv_obj_t *gap = kui_obj(b); lv_obj_set_size(gap, 10, 6);
      lv_obj_t *l = kui_list(b); char v[32]; snprintf(v, sizeof v, "%s%s", g_ext.dim_after_min ? "暗屏" : "", g_ext.night_mode ? (g_ext.dim_after_min ? " · 夜间" : "夜间") : (g_ext.dim_after_min ? "" : "关"));
      kui_row(l, "moon", "息屏与夜间", v, true, pw_open, (void *)&PAGE_POWER); kui_list_done(l); }
}
static void display_destroy(void) { }
const kui_page_def_t PAGE_DISPLAY = {"display", display_create, display_destroy, false};

/* ---------- 存储空间（原型布局：总量 + 分段条 + 分类图例 + 清理临时缓存；数据为真实读数） ---------- */
static void fmt_size(char *o, size_t cap, uint64_t b)
{
    if (b >= 1024ull * 1024 * 1024) snprintf(o, cap, "%.1f GB", b / 1073741824.0);
    else if (b >= 1024 * 1024) snprintf(o, cap, "%.1f MB", b / 1048576.0);
    else snprintf(o, cap, "%.*f KB", b < 10240 ? 1 : 0, b / 1024.0);
}
static uint64_t fsize(const char *name)
{
    char p[128]; snprintf(p, sizeof p, "%s/%s", hal_data_dir(), name);
    FILE *f = fopen(p, "rb"); if (!f) return 0;
    fseek(f, 0, SEEK_END); long n = ftell(f); fclose(f);
    return n > 0 ? (uint64_t)n : 0;
}
extern void weather_cache_clear(void);
static lv_obj_t *s_stb;
static void storage_draw(void);
static void clean_cb(lv_event_t *e) { (void)e; weather_cache_clear(); kui_toast("已清理临时缓存"); storage_draw(); }
/* r3.2：模拟器/测试注入的示意容量（与原型同一组数值）。真机始终读真实数值；注入时按原型标注「容量为示意」 */
static bool s_st_demo; static uint64_t s_st_demo_v[6];
void storage_inject(const uint64_t v[6]) { s_st_demo = v != NULL; if (v) memcpy(s_st_demo_v, v, sizeof s_st_demo_v); }
static void storage_draw(void)
{
    if (!s_stb) return;
    lv_obj_clean(s_stb);
    hal_storage_t st; hal_storage_info(&st);
    struct { const char *n; uint64_t b; lv_color_t c; } C[6] = {
        {"系统", st.app_size, T.outline},
        {"应用", fsize("apps_order.txt"), T.primary},
        {"便签", fsize("notes.json") + fsize("events.json"), T.tertiary},
        {"画作", fsize("arts.json") + fsize("draw_draft.json"), T.apricot},
        {"聊天与记忆", fsize("chats.json") + fsize("ltm.json") + fsize("ai.json"), T.secondary},
        {"临时缓存", fsize("wx_cache.json"), T.rose},
    };
    uint64_t total = st.flash_total ? st.flash_total : 32u * 1024 * 1024;
    if (s_st_demo) { for (int i = 0; i < 6; i++) C[i].b = s_st_demo_v[i]; total = 32u * 1024 * 1024; }
    uint64_t used = 0;
    for (int i = 0; i < 6; i++) used += C[i].b;
    char a[24], t[24], r[40];
    /* 按原型量尺（sim/proto_rects.py storage）绝对定位；s_stb 顶在 y=40、左右留 14 */
    const int Y0 = 40, X0 = 14;
    fmt_size(a, sizeof a, used); fmt_size(t, sizeof t, total);
    lv_obj_t *big = kui_label(s_stb, a, &kobi_font_d24, T.on_surface);
    kui_place_baseline(big, 0, 66 - Y0);
    lv_obj_update_layout(big);
    char tt[32]; snprintf(tt, sizeof tt, "/ %s", t);
    lv_obj_t *tl = kui_label(s_stb, tt, F_BODY_M, T.on_surface_var);
    kui_place_baseline(tl, lv_obj_get_width(big) + 5, 66 - Y0);
    fmt_size(a, sizeof a, total > used ? total - used : 0); snprintf(r, sizeof r, "剩余 %s", a);
    lv_obj_t *rl = kui_label(s_stb, r, F_BODY_S, T.on_surface_var);
    lv_obj_update_layout(rl);
    kui_place_baseline(rl, 294 - lv_obj_get_width(rl), 66 - Y0);
    /* 分段条：原型 flex 比例（各段最小 0.8%），2px 间隔，末段为剩余；按像素累加避免取整误差 */
    double fr[7], sum = 0;
    for (int i = 0; i < 7; i++) {
        fr[i] = i < 6 ? (double)C[i].b / total : (double)(total > used ? total - used : 0) / total;
        if (i < 6 && fr[i] < .008) fr[i] = .008;
        sum += fr[i];
    }
    double avail = 292 - 2 * 6, acc = 0;
    for (int i = 0; i < 7; i++) {
        int xa = (int)lround(acc / sum * avail) + 2 * i; acc += fr[i];
        int xb = (int)lround(acc / sum * avail) + 2 * i;
        lv_obj_t *sg = kui_obj(s_stb); lv_obj_set_pos(sg, xa, 80 - Y0); lv_obj_set_size(sg, LV_MAX(1, xb - xa), 14);
        lv_obj_set_style_radius(sg, i < 6 ? 3 : 7, 0);
        lv_obj_set_style_bg_color(sg, i < 6 ? C[i].c : T.sc_highest, 0); lv_obj_set_style_bg_opa(sg, LV_OPA_COVER, 0);
    }
    /* 图例：两列（左列 14–154，右列 166–306），行距 18.5，11.5px */
    for (int i = 0; i < 6; i++) {
        int cx = (i % 2) ? 166 - X0 : 0, by = 113 - Y0 + (int)lround((i / 2) * 18.5);
        lv_obj_t *dt = kui_obj(s_stb); lv_obj_set_size(dt, 8, 8); lv_obj_set_pos(dt, cx, by - 7);
        lv_obj_set_style_radius(dt, 4, 0); lv_obj_set_style_bg_color(dt, C[i].c, 0); lv_obj_set_style_bg_opa(dt, LV_OPA_COVER, 0);
        lv_obj_t *nl = kui_label(s_stb, C[i].n, F_BODY_M, T.on_surface);
        kui_place_baseline(nl, cx + 13, by);
        fmt_size(a, sizeof a, C[i].b);
        lv_obj_t *vl = kui_label(s_stb, a, F_BODY_M, T.on_surface_var);
        lv_obj_update_layout(vl);
        kui_place_baseline(vl, cx + 140 - lv_obj_get_width(vl), by);
    }
    lv_obj_t *cb = kui_btn(s_stb, "refresh", "清理临时缓存", BTN_TONAL, clean_cb, NULL);
    lv_obj_set_pos(cb, 0, 165 - Y0);
    lv_obj_set_style_translate_x(cb, 0, 0);
    if (C[5].b < 2048) lv_obj_add_state(cb, LV_STATE_DISABLED);
    lv_obj_update_layout(cb);
    char note[64];
    if (s_st_demo) snprintf(note, sizeof note, "容量为示意");
    else if (st.sd_present) { fmt_size(a, sizeof a, st.sd_total - st.sd_free); fmt_size(t, sizeof t, st.sd_total); snprintf(note, sizeof note, "SD 卡 %s / %s", a, t); }
    else snprintf(note, sizeof note, "未插入 SD 卡");
    lv_obj_t *nl = kui_label(s_stb, note, &kobi_font_r11, T.on_surface_var); lv_obj_set_style_text_opa(nl, 178, 0);
    lv_obj_update_layout(nl);
    lv_obj_set_pos(nl, lv_obj_get_width(cb) + 8, 165 - Y0 + (34 - lv_obj_get_height(nl)) / 2);
}
static void storage_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "存储空间", NULL);
    s_stb = kui_obj(root);
    lv_obj_set_pos(s_stb, 14, 40); lv_obj_set_size(s_stb, 292, 200);
    storage_draw();
}
static void storage_destroy(void) { s_stb = NULL; }
const kui_page_def_t PAGE_STORAGE = {"storage", storage_create, storage_destroy, false};

/* r4.1（评审 5）：机身主动开启限时配对窗口 —— 已有手机配对时，第二部手机只能在这 3 分钟内配对（打开窗口即机身确认） */
static void pairwin_cb(lv_event_t *e)
{
    (void)e;
    if (kapi_client_count() == 0) { kui_toast("还没有配对的手机，App 可以直接搜索配对"); return; }
    if (kapi_pair_window_left() > 0) { kapi_pair_window_close(); kui_toast("已关闭配对窗口"); }
    else { kapi_pair_window_open(180); kui_toast("配对窗口已打开 3 分钟，请在新手机的 App 里搜索 Kobi"); }
}
void about_pairwin_changed(void) { if (!strcmp(nav_top_id(), "about")) nav_rebuild(); }
/* ---------- 关于设备（原型四行 + 系统更新 / 恢复出厂设置；下方附硬件读数） ---------- */
static void upd_cb(lv_event_t *e) { (void)e; nav_go(&PAGE_UPDATE, NULL, VIA_SUB); }
static void about_kv(lv_obj_t *l, const char *k, const char *v)
{
    lv_obj_t *r = kui_row(l, NULL, k, NULL, false, NULL, NULL);
    lv_obj_set_height(r, 36);
    lv_obj_t *t = lv_obj_get_child(r, 0); lv_obj_set_style_text_color(t, T.on_surface_var, 0);
    lv_obj_t *vl = kui_label(r, v, &kobi_font_b12, T.on_surface); lv_label_set_long_mode(vl, LV_LABEL_LONG_DOT);
    /* r3.2：值右对齐到行内边（原型值文字右缘 x=300；首末行的圆角补块会让内容宽度测量偏差，改为值列伸展 + 右对齐） */
    lv_obj_set_flex_grow(t, 0); lv_obj_set_flex_grow(vl, 1); lv_obj_set_style_text_align(vl, LV_TEXT_ALIGN_RIGHT, 0);
}
static const char *const DATA_FILES[] = {"notes.json", "events.json", "arts.json", "draw_draft.json", "chats.json", "ltm.json", "ai.json", "apps_order.txt", "wx_cache.json", "bt_paired.json", NULL};
/* 04：恢复出厂 = 清 Wi-Fi 驱动凭据、BLE 绑定、全部 NVS 与 /data，核对后重启（hal_factory_reset） */
static void reset_go(void)
{
    if (!hal_factory_reset()) {
        for (int i = 0; DATA_FILES[i]; i++) { char p[128]; snprintf(p, sizeof p, "%s/%s", hal_data_dir(), DATA_FILES[i]); remove(p); }
        kui_toast("清除未完全成功，请重试或用 USB 整片擦除");
    }
}
static void reset2(int i, void *ud) { (void)ud; if (i == 1) reset_go(); }
static void reset1(int i, void *ud)
{
    (void)ud;
    if (i != 1) return;
    static const char *const L[] = {"取消", "清除并重启"}; static const btn_style_t S[] = {BTN_TEXT, BTN_DANGER};
    kui_dialog_show(kui_dialog("确认清除所有数据？", "此操作无法撤销，设备将重新启动。", L, S, 2, reset2, NULL));
}
static void reset_cb(lv_event_t *e)
{
    (void)e;
    static const char *const L[] = {"取消", "继续"}; static const btn_style_t S[] = {BTN_TEXT, BTN_DANGER};
    kui_dialog_show(kui_dialog("恢复出厂设置？", "将清除便签、画作、日程、聊天记录、长期记忆、模型配置、已存 Wi-Fi、蓝牙配对与全部设置。", L, S, 2, reset1, NULL));
}
static void about_go(lv_event_t *e) { nav_go((const kui_page_def_t *)lv_event_get_user_data(e), NULL, VIA_SUB); }
static void about_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "关于设备", NULL);
    hal_devinfo_t d; hal_device_info(&d);
    lv_obj_t *b = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_row(b, 6, 0);
    char v[64];
    lv_obj_t *l = kui_list(b);
    snprintf(v, sizeof v, "%s 桌宠", g_set.kobi_name); about_kv(l, "设备名称", v);
    about_kv(l, "型号", "KP-C5");   /* r3.2：与原型一致显示产品型号；开发板型号移到「硬件」 */
    about_kv(l, "系统版本", "Kobi OS 固件 " KOBI_FW_VERSION);
    /* 序列号：由 Wi-Fi MAC 生成（与原型 KBC5-xxxx-xxxx 格式一致） */
    unsigned m[6] = {0}; sscanf(d.mac, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]);
    snprintf(v, sizeof v, "KBC5-%02X%02X-%02X%02X", m[2], m[3], m[4], m[5]); about_kv(l, "序列号", v);
    kui_list_done(l);
    lv_obj_t *l2 = kui_list(b); lv_obj_set_style_margin_top(l2, 10, 0);   /* r3.2：原型两组间距 16 */
    kui_row(l2, "update", "系统更新", NULL, true, upd_cb, NULL);
    lv_obj_t *rr = kui_row(l2, "restart", "恢复出厂设置", NULL, false, reset_cb, NULL);
    lv_obj_set_style_image_recolor(lv_obj_get_child(rr, 0), T.error, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(rr, 1), T.error, 0);
    kui_list_done(l2);
    kui_sec(b, "硬件");
    lv_obj_t *l3 = kui_list(b);
    about_kv(l3, "开发板", "ESP32-C5-Touch-LCD-2.8");
    about_kv(l3, "芯片", d.chip);
    about_kv(l3, "ESP-IDF", d.idf);
    about_kv(l3, "Wi-Fi MAC", d.mac);
    snprintf(v, sizeof v, "%u / %u KB", (unsigned)(d.psram_free / 1024), (unsigned)(d.psram_total / 1024)); about_kv(l3, "PSRAM 空闲", v);
    snprintf(v, sizeof v, "%u KB", (unsigned)(d.sram_free / 1024)); about_kv(l3, "内部 SRAM 空闲", v);
    float tc, rh;
    if (hal_env_read(&tc, &rh)) { snprintf(v, sizeof v, "%.1f°C · %.0f%%RH", tc, rh); about_kv(l3, "环境温湿度", v); }
    float bv;
    if (hal_battery_voltage(&bv)) { snprintf(v, sizeof v, "%d%% · %.2f V（估算）", battery_percent(bv), bv); about_kv(l3, "电池", v); }
    static const char *const TS[] = {"未校时", "RTC", "网络校时"};
    about_kv(l3, "时间来源", TS[LV_CLAMP(0, hal_time_source(), 2)]);
    kui_list_done(l3);
    kui_sec(b, "维护");
    lv_obj_t *l4 = kui_list(b);
    kui_row(l4, "check", "硬件自检", NULL, true, about_go, (void *)&PAGE_SELFTEST);
    kui_row(l4, "save", "备份与恢复", NULL, true, about_go, (void *)&PAGE_BACKUP);
    kui_row(l4, "phone", "手机配网", NULL, true, about_go, (void *)&PAGE_PROVISION);
    kui_row(l4, "globe", "网页管理", NULL, true, about_go, (void *)&PAGE_WEBMGR);
    { char v[24]; int left = kapi_pair_window_left(); if (left < 0) snprintf(v, sizeof v, "尚未配对"); else if (left > 0) snprintf(v, sizeof v, "已打开 %d:%02d", left / 60, left % 60); else snprintf(v, sizeof v, "%d 台", kapi_client_count());
      kui_row(l4, "phone", "配对新手机", v, false, pairwin_cb, NULL); }
    kui_row(l4, "info", "启动与诊断", NULL, true, about_go, (void *)&PAGE_DIAG);
    kui_row(l4, "tune", "高级设置", NULL, true, about_go, (void *)&PAGE_ADVANCED);
    kui_list_done(l4);
}
const kui_page_def_t PAGE_ABOUT = {"about", about_create, NULL, false};

/* ---------- 系统更新（r3）：可配置更新地址；元数据含板型、版本、大小、SHA256、ECDSA 签名；下载校验后切换启动分区，
 * 新版本运行 90 秒无异常才确认（否则下次复位自动回滚）；没有更新地址时如实显示，仍可用 USB 烧录 ---------- */
static lv_obj_t *s_ub; static lv_timer_t *s_ut;
static int s_ust = -2, s_upct; static char s_umsg[96];
static void upd_draw(bool checking);
static uint32_t shown_ticket, ui_check;
void kui_update_source_changed(void)
{
    hal_ota_invalidate(); shown_ticket=0;
    if (s_ust==1) return;
    ui_check++;
    if (s_ut) {lv_timer_delete(s_ut); s_ut=NULL;}
    s_ust=-2; s_upct=0;
    if (s_ub) upd_draw(false);
}
static void upd_found(lv_timer_t *t) { (void)t; s_ut = NULL; upd_draw(false); }
static void ota_cb(int stage, int pct, const char *msg, void *ud) {
    if (ud && (uint32_t)(uintptr_t)ud!=ui_check) return;
    shown_ticket=(stage==0 && pct==100)?hal_ota_ticket():0;
    s_ust = stage; s_upct = pct; snprintf(s_umsg, sizeof s_umsg, "%s", msg ? msg : ""); if (s_ub && !s_ut) upd_draw(false); }
static void upd_check(lv_event_t *e) { (void)e; upd_draw(true); }
static void upd_install(lv_event_t *e) { (void)e;
    if (!shown_ticket || shown_ticket!=hal_ota_ticket()) {upd_draw(true); return;}
    ui_check++; s_ust = 1; s_upct = 0; snprintf(s_umsg, sizeof s_umsg, "准备下载"); upd_draw(false); hal_ota_install_async(ota_cb,NULL); }
static void url_done(const char *t, void *ud)
{
    (void)ud;
    if (t) {
        if (!*t) g_set.ota_url[0] = 0;                                    /* 清空 = 恢复默认（占位）源 */
        else if (strncmp(t, "https://", 8)) { kui_toast("更新地址必须以 https:// 开头"); if (s_ub) upd_draw(false); return; }
        else snprintf(g_set.ota_url, sizeof g_set.ota_url, "%s", t);
        kui_settings_save();
        kui_update_source_changed(); return;
    }
    if (s_ub) upd_draw(false);
}
static void upd_url(lv_event_t *e) { (void)e; kui_keyboard_open_ex("更新清单地址（https，留空恢复默认）", g_set.ota_url, KB_URL, 159, url_done, NULL); }
static void upd_reset(lv_event_t *e) { (void)e; g_set.ota_url[0] = 0; kui_settings_save(); kui_update_source_changed(); }
static void upd_draw(bool checking)
{
    if (!s_ub) return;
    lv_obj_clean(s_ub);
    if (checking) {
        lv_obj_t *c = kui_obj(s_ub); lv_obj_set_size(c, lv_pct(100), 170);
        lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN); lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(c, 10, 0);
        kui_icon(c, "refresh", 30, T.primary);
        kui_label(c, "正在检查更新", F_BODY_M, T.on_surface_var);
        if (s_ut) lv_timer_delete(s_ut);
        s_ut = lv_timer_create(upd_found, 1300, NULL); if (s_ut) lv_timer_set_repeat_count(s_ut, 1);
        s_ust = -2;
        shown_ticket=0; hal_ota_check_async(kapi_ota_url(),ota_cb,(void*)(uintptr_t)++ui_check);   /* r4.2：总有更新源（未设置时用默认占位源） */
        return;
    }
    const bool def = !strcmp(kapi_ota_url(), KOBI_OTA_DEFAULT_URL);
    lv_obj_t *h = kui_obj(s_ub); lv_obj_set_size(h, lv_pct(100), LV_SIZE_CONTENT); lv_obj_set_style_margin_top(h, 4, 0);
    lv_obj_set_flex_flow(h, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(h, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER); lv_obj_set_style_pad_column(h, 10, 0);
    kui_icon(h, "update", 26, T.primary);
    lv_obj_t *g = kui_obj(h); lv_obj_set_size(g, LV_SIZE_CONTENT, LV_SIZE_CONTENT); lv_obj_set_flex_flow(g, LV_FLEX_FLOW_COLUMN);
    kui_label(g, "Kobi OS 固件 " KOBI_FW_VERSION, &kobi_font_b14, T.on_surface);
    const char *sub = s_ust == 0 && s_upct == 100 ? s_umsg : s_ust == 0 ? "当前版本 · 已是最新版本" :
                      s_ust == 1 ? "正在下载…" : s_ust == 2 ? "安装完成" : s_ust == -1 ? s_umsg : "当前版本";
    lv_obj_t *sl = kui_label(g, sub, F_BODY_S, s_ust == -1 ? T.error : T.on_surface_var);
    lv_obj_set_width(sl, 220); lv_label_set_long_mode(sl, LV_LABEL_LONG_WRAP);
    if (s_ust == 1) {
        lv_obj_t *tr = kui_obj(s_ub); lv_obj_set_size(tr, lv_pct(100), 8); lv_obj_set_style_margin_top(tr, 12, 0);
        lv_obj_set_style_radius(tr, 4, 0); lv_obj_set_style_bg_color(tr, T.sc_highest, 0); lv_obj_set_style_bg_opa(tr, LV_OPA_COVER, 0);
        lv_obj_t *bar = kui_obj(tr); lv_obj_set_size(bar, lv_pct(LV_CLAMP(1, s_upct, 100)), 8); lv_obj_set_style_radius(bar, 4, 0);
        lv_obj_set_style_bg_color(bar, T.primary, 0); lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        return;
    }
    /* 更新源 */
    lv_obj_t *l = kui_list(s_ub); lv_obj_set_style_margin_top(l, 10, 0);
    lv_obj_t *r = kui_row(l, "globe", def ? "更新源（默认）" : "更新源（自定义）", NULL, false, upd_url, NULL);
    (void)r;
    kui_list_done(l);
    lv_obj_t *u = kui_label(s_ub, kapi_ota_url(), F_BODY_S, T.on_surface_var);
    lv_obj_set_width(u, lv_pct(100)); lv_label_set_long_mode(u, LV_LABEL_LONG_WRAP); lv_obj_set_style_margin_top(u, 6, 0); lv_obj_set_style_pad_hor(u, 4, 0);
    const char *note = "检查更新不会安装。下载前检查板型、版本和签名；新版本启动失败时自动回到旧版本。";
    lv_obj_t *n = kui_label(s_ub, note, F_BODY_M, T.on_surface_var);
    lv_obj_set_width(n, lv_pct(100)); lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(n, 5, 0); lv_obj_set_style_margin_top(n, 8, 0); lv_obj_set_style_margin_bottom(n, 10, 0);
    lv_obj_t *br = kui_obj(s_ub); lv_obj_set_size(br, lv_pct(100), LV_SIZE_CONTENT); lv_obj_set_flex_flow(br, LV_FLEX_FLOW_ROW_WRAP); lv_obj_set_style_pad_column(br, 8, 0); lv_obj_set_style_pad_row(br, 8, 0);
    if (s_ust == 0 && s_upct == 100) kui_btn(br, "update", "下载并安装", BTN_FILLED, upd_install, NULL);
    kui_btn(br, "refresh", "重新检查", BTN_TONAL, upd_check, NULL);
    kui_btn(br, "edit", "更改更新源", BTN_TEXT, upd_url, NULL);
    if (!def) kui_btn(br, "undo", "恢复默认", BTN_TEXT, upd_reset, NULL);
}
static void update_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "系统更新", NULL);
    s_ub = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(s_ub, 16, 0);
    upd_draw(s_ust!=1);
}
static void update_destroy(void) { if (s_ut) { lv_timer_delete(s_ut); s_ut = NULL; } s_ub = NULL; }
const kui_page_def_t PAGE_UPDATE = {"update", update_create, update_destroy, false};
