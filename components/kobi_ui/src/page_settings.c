/* 设置（原型 pages-settings.js）：Bento 主页 + 个性化 / AI 服务 / 网络 / 显示与声音 / 存储 / 关于 / 系统更新 */
#include "kui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

extern void nav_back_cb(lv_event_t *e);

/* ---------- Bento 卡片 ---------- */
static void bcard(lv_obj_t *grid, const char *icon, const char *name, char c, const kui_page_def_t *pg, int w, int h)
{
    lv_color_t bg, fg;
    switch (c) {
    case 'p': bg = T.primary_c; fg = T.on_primary_c; break;
    case 's': bg = T.secondary_c; fg = T.on_secondary_c; break;
    case 't': bg = T.tertiary_c; fg = T.on_tertiary_c; break;
    case 'a': bg = T.apricot_c; fg = T.on_apricot_c; break;
    case 'r': bg = T.rose_c; fg = T.on_rose_c; break;
    default: bg = T.sc_high; fg = T.on_surface; break;
    }
    lv_obj_t *b = kui_obj(grid);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, 20, 0);
    lv_obj_set_style_radius(b, 12, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_bg_color(b, lv_color_mix(fg, bg, 20), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_left(b, 12, 0); lv_obj_set_style_pad_right(b, 12, 0);
    lv_obj_set_style_pad_top(b, 11, 0); lv_obj_set_style_pad_bottom(b, 10, 0);
    lv_obj_t *ic = kui_icon(b, icon, 20, fg);
    lv_obj_t *nm = kui_label(b, name, &kobi_font_b12, fg);
    if (h < 64) {   /* 扁卡：图标与名字同一行 */
        lv_obj_align(ic, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_align(nm, LV_ALIGN_LEFT_MID, 28, 0);
    } else {
        lv_obj_align(ic, LV_ALIGN_TOP_LEFT, 0, 0);
        lv_obj_align(nm, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    }
    lv_obj_set_user_data(b, (void *)pg);
}
static void bcard_click(lv_event_t *e)
{
    lv_obj_t *t = lv_event_get_target(e);
    while (t && !lv_obj_get_user_data(t)) t = lv_obj_get_parent(t);
    if (t) nav_go((const kui_page_def_t *)lv_obj_get_user_data(t), NULL, VIA_SUB);
}
static lv_obj_t *bento(lv_obj_t *root)
{
    lv_obj_t *g = kui_obj(root);
    lv_obj_set_pos(g, 12, 46); lv_obj_set_size(g, 296, 240 - 46 - 12);
    lv_obj_set_flex_flow(g, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(g, 8, 0); lv_obj_set_style_pad_row(g, 8, 0);
    lv_obj_add_flag(g, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g, bcard_click, LV_EVENT_CLICKED, NULL);
    return g;
}
#define BC(g, i, n, c, p, w, h) do { bcard(g, i, n, c, p, w, h); lv_obj_add_flag(lv_obj_get_child(g, -1), LV_OBJ_FLAG_EVENT_BUBBLE); } while (0)

static void main_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "设置", NULL);
    lv_obj_t *g = bento(root);
    int h = (240 - 46 - 12 - 16) / 3;
    BC(g, "kobi", "个性化", 'p', &PAGE_PERSONAL, 144, h);
    BC(g, "sparkle", "AI 服务", 's', &PAGE_AISVC, 144, h);
    BC(g, "globe", "网络与连接", 't', &PAGE_NETWORK, 144, h);
    BC(g, "display", "显示与声音", 'a', &PAGE_DISPLAY, 144, h);
    BC(g, "storage", "存储空间", 'r', &PAGE_STORAGE, 144, h);
    BC(g, "info", "关于设备", 'n', &PAGE_ABOUT, 144, h);
}
const kui_page_def_t PAGE_SETTINGS = {"settings", main_create, NULL, false};

/* ---------- 个性化 ---------- */
extern const kui_page_def_t PAGE_KNAME, PAGE_PERSONA, PAGE_VOICE;
static void personal_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "个性化", NULL);
    lv_obj_t *g = bento(root);
    int h = (240 - 46 - 12 - 8) / 2;
    BC(g, "kobi", "角色外观", 'p', &PAGE_APPEARANCE, 144, h);
    BC(g, "badge", "角色名称", 's', &PAGE_KNAME, 144, h);
    BC(g, "mood", "性格与语言", 't', &PAGE_PERSONA, 144, h);
    BC(g, "wave", "语音音色", 'a', &PAGE_VOICE, 144, h);
}
const kui_page_def_t PAGE_PERSONAL = {"personal", personal_create, NULL, false};

/* 角色外观：六种皮肤 */
static const char *SKIN_NAMES[] = {"Bloub", "卵石", "云朵", "软方", "胶囊", "水滴"};
static const int SKIN_IDX[] = {0, 1, 6, 2, 3, 7};   /* 引擎形状下标：cercle galet nuage squircle capsule goutte */
static kobi_t *s_prev_k;
static lv_obj_t *s_skin_grid;
static void skin_draw(void);
static void skin_cb(lv_event_t *e)
{
    g_set.shape = (int)(intptr_t)lv_event_get_user_data(e);
    kui_settings_save();
    kobi_set_shape(s_prev_k, SKIN_IDX[g_set.shape]);
    if (KOBI) kobi_set_shape(KOBI, SKIN_IDX[g_set.shape]);
    skin_draw();
}
static void skin_draw(void)
{
    lv_obj_clean(s_skin_grid);
    for (int i = 0; i < 6; i++) {
        bool on = g_set.shape == i;
        lv_obj_t *b = kui_obj(s_skin_grid);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(b, 76, 56);
        lv_obj_set_style_radius(b, on ? 16 : 14, 0);
        lv_obj_set_style_bg_color(b, on ? T.primary_c : T.sc_low, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_t *l = kui_label(b, SKIN_NAMES[i], &kobi_font_b12, on ? T.on_primary_c : T.on_surface);
        lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -6);
        lv_obj_t *ic = kui_icon(b, "kobi", 20, on ? T.on_primary_c : T.on_surface);
        lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 8);
        lv_obj_add_event_cb(b, skin_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
}
static void appear_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "角色外观", NULL);
    s_prev_k = kobi_create(root, 120);
    kobi_set_pos(s_prev_k, 66, 136, 1);
    kobi_set_shape(s_prev_k, SKIN_IDX[g_set.shape]);
    s_skin_grid = kui_obj(root);
    lv_obj_set_pos(s_skin_grid, 132, 48); lv_obj_set_size(s_skin_grid, 176, 184);
    lv_obj_set_flex_flow(s_skin_grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(s_skin_grid, 6, 0); lv_obj_set_style_pad_row(s_skin_grid, 6, 0);
    skin_draw();
}
static void appear_destroy(void) { kobi_destroy(s_prev_k); s_prev_k = NULL; s_skin_grid = NULL; }
const kui_page_def_t PAGE_APPEARANCE = {"appearance", appear_create, appear_destroy, false};

/* 角色名称 */
static lv_obj_t *s_name_l; static kobi_t *s_nk;
static void name_done(const char *t, void *ud)
{
    (void)ud;
    if (!t || !*t) return;
    snprintf(g_set.kobi_name, sizeof g_set.kobi_name, "%s", t);
    kui_settings_save();
    if (s_name_l) lv_label_set_text(s_name_l, g_set.kobi_name);
    if (s_nk) kobi_emote(s_nk, "happy", 1200);
}
static void name_edit(lv_event_t *e) { (void)e; kui_keyboard_open("角色名称", g_set.kobi_name, false, name_done, NULL); }
static void kname_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "角色名称", NULL);
    s_nk = kobi_create(root, 120);
    kobi_set_pos(s_nk, 70, 132, 1);
    lv_obj_t *f = kui_obj(root);
    lv_obj_add_flag(f, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(f, 140, 82); lv_obj_set_size(f, 164, 46);
    lv_obj_set_style_radius(f, 12, 0); lv_obj_set_style_bg_color(f, T.sc_high, 0); lv_obj_set_style_bg_opa(f, LV_OPA_COVER, 0);
    lv_obj_t *cap = kui_label(f, "名称", &kobi_font_r11, T.on_surface_var); lv_obj_set_pos(cap, 12, 5);
    s_name_l = kui_label(f, g_set.kobi_name, F_TITLE_M, T.on_surface); lv_obj_set_pos(s_name_l, 12, 21);
    lv_obj_t *pen = kui_icon(f, "edit", 18, T.on_surface_var); lv_obj_align(pen, LV_ALIGN_RIGHT_MID, -10, 0);
    lv_obj_add_event_cb(f, name_edit, LV_EVENT_CLICKED, NULL);
}
static void kname_destroy(void) { kobi_destroy(s_nk); s_nk = NULL; s_name_l = NULL; }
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
static void pers_cb(int i) { g_set.personality = i; kui_settings_save(); }
static void lang_cb(int i) { (void)i; }
static void persona_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "性格与语言", NULL);
    lv_obj_t *b = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_row(b, 6, 0);
    sec_label(b, "性格");
    lv_obj_t *box = kui_obj(b); lv_obj_set_size(box, lv_pct(100), 74);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW_WRAP); lv_obj_set_style_pad_row(box, 6, 0); lv_obj_set_style_pad_column(box, 6, 0);
    static const char *const P2a[] = {"温柔", "活泼"}, *const P2b[] = {"平静", "调皮"};
    (void)P2a; (void)P2b;
    s_g1 = mk_group(box, PERS, 4, g_set.personality, pers_cb);
    sec_label(b, "语言");
    s_g2 = mk_group(b, LANGS, 3, 0, lang_cb);
    lv_obj_t *n = kui_label(b, "界面语言目前仅提供简体中文；AI 回复语言跟随对话。", &kobi_font_r11, T.on_surface_var);
    lv_obj_set_width(n, lv_pct(100)); lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_left(n, 10, 0);
}
static void persona_destroy(void) { lv_free(s_g1); lv_free(s_g2); s_g1 = s_g2 = NULL; }
const kui_page_def_t PAGE_PERSONA = {"persona", persona_create, persona_destroy, false};

/* 语音音色：映射到 OpenAI TTS voice */
static const char *VOICE_NAMES[] = {"软糯", "清亮", "温和", "元气"};
static const char *VOICE_IDS[] = {"nova", "shimmer", "alloy", "coral"};
static lv_obj_t *s_vlist;
static void voice_draw(void);
static void voice_pick(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    g_set.voice = i; snprintf(g_set.tts_voice, sizeof g_set.tts_voice, "%s", VOICE_IDS[i]);
    kui_settings_save(); voice_draw();
}
static void voice_done(bool ok, const char *m, void *ud) { (void)ud; if (!ok) kui_toast(m && *m ? m : "试听失败"); }
static void voice_try(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (!kobi_settings_ai_ready(&g_set)) { kui_toast("请先在 AI 服务里配置 API"); return; }
    hal_ai_cfg_t c; snprintf(c.base, sizeof c.base, "%s", g_set.ai_base); snprintf(c.key, sizeof c.key, "%s", g_set.ai_key);
    snprintf(c.model, sizeof c.model, "%s", g_set.tts_model);
    hal_tts_async(&c, VOICE_IDS[i], "你好呀，我是你的桌宠。", voice_done, NULL);
}
static void voice_draw(void)
{
    lv_obj_clean(s_vlist);
    for (int i = 0; i < 4; i++) {
        lv_obj_t *r = kui_row(s_vlist, g_set.voice == i ? "sel" : "unsel", VOICE_NAMES[i], VOICE_IDS[i], false, voice_pick, (void *)(intptr_t)i);
        lv_obj_t *pb = kui_ibtn(r, "play", 18, IB_PLAIN, voice_try, (void *)(intptr_t)i);
        lv_obj_set_size(pb, 32, 32);
    }
}
static void voice_create(lv_obj_t *root, void *p) { (void)p; kui_bar(root, "语音音色", NULL); s_vlist = kui_scroll_body(root, 40); voice_draw(); }
static void voice_destroy(void) { s_vlist = NULL; }
const kui_page_def_t PAGE_VOICE = {"voice", voice_create, voice_destroy, false};

/* ---------- AI 服务：模型与 API ---------- */
static void go_page_cb(lv_event_t *e) { nav_go((const kui_page_def_t *)lv_event_get_user_data(e), NULL, VIA_SUB); }
static lv_obj_t *s_ai_list;
static void ai_draw(void);
static char *s_edit_target; static size_t s_edit_cap;
static void ai_field_done(const char *t, void *ud)
{
    (void)ud;
    if (!t) return;
    snprintf(s_edit_target, s_edit_cap, "%s", t);
    kobi_settings_sanitize(&g_set);
    kui_settings_save();
    if (s_ai_list) ai_draw();
}
static void ai_field(lv_event_t *e)
{
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    const char *title = "";
    switch (k) {
    case 0: s_edit_target = g_set.ai_base; s_edit_cap = sizeof g_set.ai_base; title = "Base URL"; break;
    case 1: s_edit_target = g_set.ai_key; s_edit_cap = sizeof g_set.ai_key; title = "API Key"; break;
    case 2: s_edit_target = g_set.ai_model; s_edit_cap = sizeof g_set.ai_model; title = "对话模型"; break;
    case 3: s_edit_target = g_set.stt_model; s_edit_cap = sizeof g_set.stt_model; title = "STT 模型"; break;
    case 4: s_edit_target = g_set.tts_model; s_edit_cap = sizeof g_set.tts_model; title = "TTS 模型"; break;
    default: s_edit_target = g_set.tts_voice; s_edit_cap = sizeof g_set.tts_voice; title = "TTS 音色"; break;
    }
    kui_keyboard_open(title, k == 1 ? "" : s_edit_target, k == 1, ai_field_done, NULL);
}
static void test_got(const char *delta, bool done, const char *err, void *ud)
{
    (void)ud; (void)delta;
    if (done) kui_toast(err ? err : "连接成功");
}
static void ai_test(lv_event_t *e)
{
    (void)e;
    if (!kobi_settings_ai_ready(&g_set)) { kui_toast("请先填写 Base URL、Key 和模型"); return; }
    hal_ai_cfg_t c; snprintf(c.base, sizeof c.base, "%s", g_set.ai_base); snprintf(c.key, sizeof c.key, "%s", g_set.ai_key);
    snprintf(c.model, sizeof c.model, "%s", g_set.ai_model);
    const char *t[] = {"只回复：好"}; int r[] = {0};
    char *m = ai_build_messages(g_set.kobi_name, t, r, 1);
    hal_ai_chat_async(&c, m, test_got, NULL);
    free(m);
    kui_toast("正在测试连接…");
}
static void ai_draw(void)
{
    lv_obj_clean(s_ai_list);
    char mk[48]; kobi_mask_key(g_set.ai_key, mk, sizeof mk);
    lv_obj_t *st = kui_label(s_ai_list, kobi_settings_ai_ready(&g_set) ? "OpenAI 兼容接口 · 已配置" : "OpenAI 兼容接口 · 未配置", &kobi_font_b12, kobi_settings_ai_ready(&g_set) ? T.primary : T.error);
    lv_obj_set_style_pad_left(st, 10, 0);
    kui_row(s_ai_list, "globe", "Base URL", g_set.ai_base, true, ai_field, (void *)0);
    kui_row(s_ai_list, "key", "API Key", mk, true, ai_field, (void *)1);
    kui_row(s_ai_list, "cube", "对话模型", g_set.ai_model, true, ai_field, (void *)2);
    sec_label(s_ai_list, "语音服务");
    kui_row(s_ai_list, "mic", "STT 模型", g_set.stt_model, true, ai_field, (void *)3);
    kui_row(s_ai_list, "speaker", "TTS 模型", g_set.tts_model, true, ai_field, (void *)4);
    kui_row(s_ai_list, "wave", "TTS 音色", g_set.tts_voice, true, ai_field, (void *)5);
    sec_label(s_ai_list, "更多");
    kui_row(s_ai_list, "cube", "默认模型", g_set.ai_model, true, go_page_cb, (void *)&PAGE_DEFMODEL);
    kui_row(s_ai_list, "bulb", "对话记忆", NULL, true, go_page_cb, (void *)&PAGE_MEMORY);
    lv_obj_t *row = kui_obj(s_ai_list); lv_obj_set_size(row, lv_pct(100), 44);
    lv_obj_t *tb = kui_btn(row, "api", "测试连接", BTN_PTONAL, ai_test, NULL);
    lv_obj_align(tb, LV_ALIGN_LEFT_MID, 0, 0);
}
static void aisvc_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "AI 服务", NULL);
    s_ai_list = kui_scroll_body(root, 40);
    ai_draw();
}
static void aisvc_destroy(void) { s_ai_list = NULL; }
const kui_page_def_t PAGE_AISVC = {"aisvc", aisvc_create, aisvc_destroy, false};

/* ---------- 网络与连接 ---------- */
static void network_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "网络与连接", NULL);
    lv_obj_t *g = bento(root);
    lv_obj_set_style_pad_top(g, 40, 0);
    BC(g, "wifi", "Wi-Fi", 't', &PAGE_WIFI, 144, 86);
    BC(g, "bt", "蓝牙", 's', &PAGE_BT, 144, 86);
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
    s_naps = n > 20 ? 20 : n;
    memcpy(s_aps, aps, sizeof(hal_ap_t) * s_naps);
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
    hal_wifi_connect_async(s_conn_ssid, t, conn_got, NULL);
    kui_toast("正在连接…");
}
static void ap_click(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    snprintf(s_conn_ssid, sizeof s_conn_ssid, "%s", s_aps[i].ssid);
    if (s_aps[i].secure) kui_keyboard_open(s_aps[i].ssid, "", true, pass_done, NULL);
    else { hal_wifi_connect_async(s_conn_ssid, "", conn_got, NULL); kui_toast("正在连接…"); }
}
static void wifi_sw(lv_event_t *e)
{
    g_set.wifi_on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    hal_wifi_enable(g_set.wifi_on); kui_settings_save();
    if (g_set.wifi_on) { s_scanning = true; hal_wifi_scan_async(scan_got, NULL); }
    wifi_draw();
}
static void wifi_scan(lv_event_t *e) { (void)e; if (!g_set.wifi_on) return; s_scanning = true; hal_wifi_scan_async(scan_got, NULL); wifi_draw(); }
static void forget_cb(lv_event_t *e) { (void)e; char s[33]; hal_wifi_state(s, sizeof s); hal_wifi_forget(s); kui_toast("已忽略此网络"); wifi_draw(); }
static void wifi_draw(void)
{
    lv_obj_clean(s_wl);
    lv_obj_t *r = kui_row(s_wl, NULL, "Wi-Fi", NULL, false, NULL, NULL);
    lv_obj_set_style_radius(r, 16, 0);
    kui_switch(r, g_set.wifi_on, wifi_sw, NULL);
    if (!g_set.wifi_on) return;
    char ss[33] = {0};
    hal_wifi_state_t st = hal_wifi_state(ss, sizeof ss);
    if (st == HAL_WIFI_CONNECTED || st == HAL_WIFI_CONNECTING) {
        lv_obj_t *c = kui_row(s_wl, "wifi", ss, st == HAL_WIFI_CONNECTED ? "已连接" : "连接中…", false, NULL, NULL);
        lv_obj_set_style_bg_color(c, T.primary_c, 0); lv_obj_set_style_radius(c, 16, 0);
        if (st == HAL_WIFI_CONNECTED) { lv_obj_t *fb = kui_ibtn(c, "close", 18, IB_PLAIN, forget_cb, NULL); lv_obj_set_size(fb, 32, 32); }
    }
    lv_obj_t *h = kui_obj(s_wl); lv_obj_set_size(h, lv_pct(100), 24);
    lv_obj_t *hl = kui_label(h, "可用网络", &kobi_font_b12, T.primary); lv_obj_align(hl, LV_ALIGN_LEFT_MID, 10, 2);
    lv_obj_t *hr = kui_label(h, s_scanning ? "正在扫描…" : "", &kobi_font_r11, T.on_surface_var); lv_obj_align(hr, LV_ALIGN_RIGHT_MID, -10, 2);
    for (int i = 0; i < s_naps; i++) {
        if (!strcmp(s_aps[i].ssid, ss)) continue;
        char v[24]; snprintf(v, sizeof v, "%s%s", s_aps[i].band5g ? "5G " : "", s_aps[i].secure ? "🔒" : "");
        lv_obj_t *row = kui_row(s_wl, "wifi", s_aps[i].ssid, s_aps[i].band5g ? "5G" : NULL, false, ap_click, (void *)(intptr_t)i);
        if (s_aps[i].secure) kui_icon(row, "lock", 16, T.on_surface_var);
    }
    if (!s_naps && !s_scanning) kui_label(s_wl, "  未发现网络，点右上角重新扫描", F_BODY_S, T.on_surface_var);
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

/* 蓝牙：真实 BLE 扫描列表 */
static lv_obj_t *s_bl; static hal_ble_dev_t s_devs[24]; static int s_ndev; static bool s_bscan;
static void bt_draw(void);
static void ble_got(const hal_ble_dev_t *d, int n, bool done, void *ud)
{
    (void)ud;
    s_ndev = n > 24 ? 24 : n; memcpy(s_devs, d, sizeof(hal_ble_dev_t) * s_ndev);
    s_bscan = !done;
    if (s_bl) bt_draw();
}
static void bt_sw(lv_event_t *e)
{
    g_set.bt_on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    hal_ble_enable(g_set.bt_on); kui_settings_save();
    if (g_set.bt_on) { s_bscan = true; hal_ble_scan_async(6, ble_got, NULL); }
    bt_draw();
}
static void bt_scan(lv_event_t *e) { (void)e; if (!g_set.bt_on) return; s_bscan = true; hal_ble_scan_async(6, ble_got, NULL); bt_draw(); }
static void bt_dev(lv_event_t *e) { (void)e; kui_toast("BLE 配对将在后续版本支持"); }
static void bt_draw(void)
{
    lv_obj_clean(s_bl);
    lv_obj_t *r = kui_row(s_bl, NULL, "蓝牙", NULL, false, NULL, NULL);
    lv_obj_set_style_radius(r, 16, 0);
    kui_switch(r, g_set.bt_on, bt_sw, NULL);
    if (!g_set.bt_on) return;
    lv_obj_t *h = kui_obj(s_bl); lv_obj_set_size(h, lv_pct(100), 24);
    lv_obj_t *hl = kui_label(h, "附近的 BLE 设备", &kobi_font_b12, T.primary); lv_obj_align(hl, LV_ALIGN_LEFT_MID, 10, 2);
    lv_obj_t *hr = kui_label(h, s_bscan ? "正在扫描…" : "", &kobi_font_r11, T.on_surface_var); lv_obj_align(hr, LV_ALIGN_RIGHT_MID, -10, 2);
    for (int i = 0; i < s_ndev; i++) {
        char v[24]; snprintf(v, sizeof v, "%d dBm", s_devs[i].rssi);
        kui_row(s_bl, "phone", s_devs[i].name[0] ? s_devs[i].name : s_devs[i].addr, v, false, bt_dev, NULL);
    }
}
static void bt_create(lv_obj_t *root, void *p)
{
    (void)p;
    lv_obj_t *right;
    kui_bar(root, "蓝牙", &right);
    kui_ibtn(right, "refresh", 20, IB_PLAIN, bt_scan, NULL);
    s_bl = kui_scroll_body(root, 40);
    if (g_set.bt_on && !s_ndev) { s_bscan = true; hal_ble_scan_async(6, ble_got, NULL); }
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
static grp_t *s_tg;
static void theme_cb(int i) { kui_set_theme(i == 1); }
static void display_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "显示与声音", NULL);
    lv_obj_t *b = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(b, 12, 0);
    lv_obj_set_style_pad_row(b, 4, 0);
    kui_label(b, "亮度", &kobi_font_b12, T.on_surface_var);
    kui_slider(b, 296, g_set.brightness, "bright", d_bright, NULL);
    kui_label(b, "媒体音量", &kobi_font_b12, T.on_surface_var);
    kui_slider(b, 296, g_set.volume, "vol", d_vol, NULL);
    kui_label(b, "主题", &kobi_font_b12, T.on_surface_var);
    s_tg = mk_group(b, THEMES, 2, g_set.theme, theme_cb);
}
static void display_destroy(void) { lv_free(s_tg); s_tg = NULL; }
const kui_page_def_t PAGE_DISPLAY = {"display", display_create, display_destroy, false};

/* ---------- 存储空间：真实分区与 SD 卡容量 ---------- */
static void fmt_size(char *o, size_t cap, uint64_t b)
{
    if (b >= 1024ull * 1024 * 1024) snprintf(o, cap, "%.1f GB", b / 1073741824.0);
    else if (b >= 1024 * 1024) snprintf(o, cap, "%.1f MB", b / 1048576.0);
    else snprintf(o, cap, "%.1f KB", b / 1024.0);
}
static void storage_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "存储空间", NULL);
    hal_storage_t s; hal_storage_info(&s);
    lv_obj_t *b = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(b, 12, 0); lv_obj_set_style_pad_row(b, 6, 0);
    char a[32], t[32], line[96];
    uint64_t used = (uint64_t)s.app_size + s.data_used;
    fmt_size(a, sizeof a, used); fmt_size(t, sizeof t, s.flash_total);
    lv_obj_t *hd = kui_obj(b); lv_obj_set_size(hd, lv_pct(100), 30);
    lv_obj_t *big = kui_label(hd, a, &kobi_font_d22, T.on_surface); lv_obj_align(big, LV_ALIGN_LEFT_MID, 0, 0);
    snprintf(line, sizeof line, "/ %s Flash", t);
    lv_obj_t *tot = kui_label(hd, line, &kobi_font_r11, T.on_surface_var); lv_obj_align_to(tot, big, LV_ALIGN_OUT_RIGHT_BOTTOM, 6, -3);
    /* 分段条：固件 / 用户数据 / 空闲 */
    lv_obj_t *bar = kui_obj(b); lv_obj_set_size(bar, 296, 12); lv_obj_set_style_radius(bar, 6, 0);
    lv_obj_set_style_bg_color(bar, T.sc_highest, 0); lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0); lv_obj_set_style_clip_corner(bar, true, 0);
    int w1 = s.flash_total ? (int)(296.0 * s.app_size / s.flash_total) : 0, w2 = s.flash_total ? (int)(296.0 * s.data_used / s.flash_total) : 0;
    lv_obj_t *s1 = kui_obj(bar); lv_obj_set_size(s1, LV_MAX(2, w1), 12); lv_obj_set_style_bg_color(s1, T.outline, 0); lv_obj_set_style_bg_opa(s1, LV_OPA_COVER, 0);
    lv_obj_t *s2 = kui_obj(bar); lv_obj_set_size(s2, LV_MAX(2, w2), 12); lv_obj_set_x(s2, w1 + 2); lv_obj_set_style_bg_color(s2, T.primary, 0); lv_obj_set_style_bg_opa(s2, LV_OPA_COVER, 0);
    fmt_size(a, sizeof a, s.app_size); fmt_size(t, sizeof t, s.app_part);
    snprintf(line, sizeof line, "%s / 分区 %s", a, t);
    kui_row(b, "cube", "系统固件", line, false, NULL, NULL);
    fmt_size(a, sizeof a, s.data_used); fmt_size(t, sizeof t, s.data_total);
    snprintf(line, sizeof line, "%s / %s", a, t);
    kui_row(b, "box", "用户数据（FAT）", line, false, NULL, NULL);
    if (s.sd_present) { fmt_size(a, sizeof a, s.sd_total - s.sd_free); fmt_size(t, sizeof t, s.sd_total); snprintf(line, sizeof line, "%s / %s", a, t); }
    else snprintf(line, sizeof line, "未插入");
    kui_row(b, "storage", "Micro SD 卡", line, false, NULL, NULL);
}
const kui_page_def_t PAGE_STORAGE = {"storage", storage_create, NULL, false};

/* ---------- 关于设备 ---------- */
static void upd_cb(lv_event_t *e) { (void)e; nav_go(&PAGE_UPDATE, NULL, VIA_SUB); }
static void about_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "关于设备", NULL);
    hal_devinfo_t d; hal_device_info(&d);
    lv_obj_t *b = kui_scroll_body(root, 40);
    char v[64];
    kui_row(b, NULL, "设备名称", g_set.kobi_name, false, NULL, NULL);
    kui_row(b, NULL, "型号", "ESP32-C5-Touch-LCD-2.8", false, NULL, NULL);
    kui_row(b, NULL, "系统版本", "Kobi OS 固件 r1", false, NULL, NULL);
    kui_row(b, NULL, "芯片", d.chip, false, NULL, NULL);
    kui_row(b, NULL, "ESP-IDF", d.idf, false, NULL, NULL);
    kui_row(b, NULL, "Wi-Fi MAC", d.mac, false, NULL, NULL);
    snprintf(v, sizeof v, "%u KB 空闲 / %u KB", (unsigned)(d.psram_free / 1024), (unsigned)(d.psram_total / 1024));
    kui_row(b, NULL, "PSRAM", v, false, NULL, NULL);
    snprintf(v, sizeof v, "%u KB 空闲", (unsigned)(d.sram_free / 1024));
    kui_row(b, NULL, "内部 SRAM", v, false, NULL, NULL);
    float tc, rh;
    if (hal_env_read(&tc, &rh)) { snprintf(v, sizeof v, "%.1f°C · %.0f%%RH", tc, rh); kui_row(b, NULL, "环境温湿度（SHTC3）", v, false, NULL, NULL); }
    float bv;
    if (hal_battery_voltage(&bv)) { snprintf(v, sizeof v, "%.2f V", bv); kui_row(b, NULL, "电池电压", v, false, NULL, NULL); }
    kui_row(b, "update", "系统更新", NULL, true, upd_cb, NULL);
}
const kui_page_def_t PAGE_ABOUT = {"about", about_create, NULL, false};

/* ---------- 系统更新（占位：无 OTA 服务器） ---------- */
static void update_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, "系统更新", NULL);
    lv_obj_t *c = kui_obj(root);
    lv_obj_set_size(c, 260, LV_SIZE_CONTENT); lv_obj_align(c, LV_ALIGN_CENTER, 0, 14);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(c, 8, 0);
    kui_icon(c, "update", 24, T.primary);
    kui_label(c, "当前版本 Kobi OS 固件 r1", F_TITLE_M, T.on_surface);
    lv_obj_t *l = kui_label(c, "在线更新需要 OTA 服务器，当前为占位。分区表已预留双 OTA 分区，可用 USB 烧录新版本。", F_BODY_S, T.on_surface_var);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_width(l, 250); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
}
const kui_page_def_t PAGE_UPDATE = {"update", update_create, NULL, false};
