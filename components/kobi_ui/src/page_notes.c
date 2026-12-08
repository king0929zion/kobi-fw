/* 便签（原型 pages-apps.js notes/noteEdit）：列表、全文搜索、置顶和删除、文字和勾选项混排、自动保存、新建空便签丢弃。
 * 数据保存在 <数据目录>/notes.json（真机为 FAT 用户数据分区）。 */
#include "kui.h"
#include "cJSON.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <time.h>

void kui_rel_time(time_t ts, char *out, size_t cap)
{
    struct tm now; hal_time_now(&now);
    struct tm t; localtime_r(&ts, &t);
    if (t.tm_year == now.tm_year && t.tm_yday == now.tm_yday) snprintf(out, cap, "%02d:%02d", t.tm_hour, t.tm_min);
    else if (t.tm_year == now.tm_year && t.tm_yday == now.tm_yday - 1) snprintf(out, cap, "昨天");
    else snprintf(out, cap, "%d月%d日", t.tm_mon + 1, t.tm_mday);
}
lv_obj_t *kui_fab(lv_obj_t *page, const char *icon, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *f = kui_obj(page);
    lv_obj_add_flag(f, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(f, 48, 48);
    lv_obj_align(f, LV_ALIGN_BOTTOM_RIGHT, -12, -12);
    lv_obj_set_style_radius(f, 16, 0);
    lv_obj_set_style_radius(f, 24, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(f, T.primary_c, 0); lv_obj_set_style_bg_opa(f, LV_OPA_COVER, 0);
    lv_obj_t *i = kui_icon(f, icon, 24, T.on_primary_c); lv_obj_center(i);
    lv_obj_add_event_cb(f, cb, LV_EVENT_CLICKED, ud);
    return f;
}

/* ---------------- 数据 ---------------- */
#define MAXB 24
typedef struct { bool check, c; char *v; } blk_t;
typedef struct { int id; char title[124]; blk_t b[MAXB]; int nb; bool pinned; time_t ts; } note_t;
static note_t *N; static int NN, NCAP;
static bool s_loaded;
static time_t now_t(void) { struct tm tm; hal_time_now(&tm); return mktime(&tm); }
static void path(char *o, size_t c) { snprintf(o, c, "%s/notes.json", hal_data_dir()); }
static bool s_corrupt;   /* 读不出来（主档与 .bak 都坏）：不覆盖原档 */
static char *notes_json(void)
{
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < NN; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", N[i].id); cJSON_AddStringToObject(o, "title", N[i].title);
        cJSON_AddBoolToObject(o, "pinned", N[i].pinned); cJSON_AddNumberToObject(o, "ts", (double)N[i].ts);
        cJSON *bl = cJSON_AddArrayToObject(o, "blocks");
        for (int k = 0; k < N[i].nb; k++) {
            cJSON *b = cJSON_CreateObject();
            cJSON_AddStringToObject(b, "t", N[i].b[k].check ? "check" : "text");
            cJSON_AddStringToObject(b, "v", N[i].b[k].v ? N[i].b[k].v : "");
            if (N[i].b[k].check) cJSON_AddBoolToObject(b, "c", N[i].b[k].c);
            cJSON_AddItemToArray(bl, b);
        }
        cJSON_AddItemToArray(a, o);
    }
    char *s = cJSON_PrintUnformatted(a); cJSON_Delete(a);
    return s;
}
static void notes_save(void)
{
    if (s_corrupt) { kui_toast("便签文件损坏，已停止保存以保护原档"); return; }
    char *s = notes_json(); kui_save_file("notes.json", s); free(s);
    { extern void kapi_touch(const char *c); kapi_touch("notes"); }   /* r4.0：设备上改了便签 → 推给 App */
}
static note_t *add_note(void)
{
    if (NN == NCAP) { NCAP = NCAP ? NCAP * 2 : 8; N = (note_t *)realloc(N, sizeof(note_t) * NCAP); }
    note_t *n = &N[NN++]; memset(n, 0, sizeof *n);
    return n;
}
static void notes_parse(cJSON *a)
{
    cJSON *o;
    cJSON_ArrayForEach(o, a) {
        if (!cJSON_IsObject(o)) continue;
        note_t *n = add_note();
        n->id = cJSON_IsNumber(cJSON_GetObjectItem(o, "id")) ? cJSON_GetObjectItem(o, "id")->valueint : NN;
        cJSON *t = cJSON_GetObjectItem(o, "title"); if (cJSON_IsString(t)) snprintf(n->title, sizeof n->title, "%s", t->valuestring);
        n->pinned = cJSON_IsTrue(cJSON_GetObjectItem(o, "pinned"));
        cJSON *ts = cJSON_GetObjectItem(o, "ts"); n->ts = cJSON_IsNumber(ts) ? (time_t)ts->valuedouble : now_t();
        cJSON *b;
        cJSON_ArrayForEach(b, cJSON_GetObjectItem(o, "blocks")) {
            if (n->nb >= MAXB) break;
            cJSON *ty = cJSON_GetObjectItem(b, "t"), *v = cJSON_GetObjectItem(b, "v");
            n->b[n->nb++] = (blk_t){cJSON_IsString(ty) && !strcmp(ty->valuestring, "check"), cJSON_IsTrue(cJSON_GetObjectItem(b, "c")), strdup(cJSON_IsString(v) ? v->valuestring : "")};
        }
    }
}
static void notes_load(void)
{
    if (s_loaded) return;
    s_loaded = true;
    char *s = kui_load_file("notes.json", 1024 * 1024, &s_corrupt);
    if (!s) {
        if (!kui_demo_on()) return;   /* 05：首次为空状态；演示数据仅在用户打开「演示数据」时加载 */
        note_t *n = add_note(); n->id = 1; snprintf(n->title, sizeof n->title, "周末清单"); n->pinned = true; n->ts = now_t() - 72000;   /* 与原型一致：20 小时前 */
        n->b[0] = (blk_t){true, true, strdup("买咖啡豆")}; n->b[1] = (blk_t){true, false, strdup("给植物浇水")}; n->b[2] = (blk_t){false, false, strdup("记得把画板里的小猫画完。")}; n->nb = 3;
        n = add_note(); n->id = 2; snprintf(n->title, sizeof n->title, "灵感"); n->ts = now_t() - 7200;
        n->b[0] = (blk_t){false, false, strdup("Kobi 的待机动作可以再多一点歪头。")}; n->nb = 1;
        return;
    }
    cJSON *a = cJSON_Parse(s); free(s);
    notes_parse(a);
    cJSON_Delete(a);
}
static void free_note(note_t *n) { for (int k = 0; k < n->nb; k++) free(n->b[k].v); }
static int find(int id) { for (int i = 0; i < NN; i++) if (N[i].id == id) return i; return -1; }

/* ---------------- 列表 ---------------- */
static lv_obj_t *s_list, *s_qbar;
static char s_q[64];
static int s_menu_id;
static void list_draw(void);
static void open_note(lv_event_t *e) { int id = (int)(intptr_t)lv_event_get_user_data(e); nav_go(&PAGE_NOTE_EDIT, (void *)(intptr_t)id, VIA_SUB); }
static void del_yes(bool y, void *ud)
{
    (void)ud;
    int i = find(s_menu_id);
    if (!y || i < 0) return;
    free_note(&N[i]); memmove(&N[i], &N[i + 1], sizeof(note_t) * (NN - i - 1)); NN--;
    notes_save(); list_draw();
}
static void menu_cb(int k, void *ud)
{
    (void)ud;
    int i = find(s_menu_id); if (i < 0) return;
    if (k == 0) { N[i].pinned = !N[i].pinned; notes_save(); list_draw(); }
    else kui_confirm("删除这条便签？", "", "删除", true, del_yes, NULL);
}
static void long_note(lv_event_t *e)
{
    s_menu_id = (int)(intptr_t)lv_event_get_user_data(e);
    int i = find(s_menu_id); if (i < 0) return;
    lv_area_t a; lv_obj_get_coords(lv_event_get_current_target(e), &a);
    static const char *lab[2], *ic[] = {"pin", "del"};
    lab[0] = N[i].pinned ? "取消置顶" : "置顶"; lab[1] = "删除";
    kui_menu(a.x2 - 140, a.y1 + 20, lab, ic, 2, 1, menu_cb, NULL);
}
static bool match(const note_t *n)
{
    if (!s_q[0]) return true;
    if (strstr(n->title, s_q)) return true;
    for (int k = 0; k < n->nb; k++) if (n->b[k].v && strstr(n->b[k].v, s_q)) return true;
    return false;
}
static int cmp(const void *a, const void *b)
{
    const note_t *x = (const note_t *)a, *y = (const note_t *)b;
    if (x->pinned != y->pinned) return x->pinned ? -1 : 1;
    return y->ts > x->ts ? 1 : y->ts < x->ts ? -1 : 0;
}
static void clear_q(lv_event_t *e) { (void)e; s_q[0] = 0; list_draw(); }
static void list_draw(void)
{
    lv_obj_clean(s_list);
    qsort(N, NN, sizeof(note_t), cmp);
    if (s_q[0]) {
        lv_obj_t *chip = kui_btn(s_list, "search", s_q, BTN_PTONAL, clear_q, NULL);
        lv_obj_set_height(chip, 28);
        kui_icon(chip, "close", 14, T.on_primary_c);
    }
    int shown = 0;
    for (int i = 0; i < NN; i++) {
        note_t *n = &N[i];
        if (!match(n)) continue;
        shown++;
        lv_obj_t *c = kui_obj(s_list);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        /* r3.2：按原型量尺绝对定位（原型卡片：有置顶图标 69.5 高、无 67 高；标题/正文/时间三行） */
        int pin = n->pinned ? 1 : 0;
        lv_obj_set_size(c, lv_pct(100), pin ? 70 : 67);
        lv_obj_set_style_bg_color(c, T.sc_low, 0); lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(c, 16, 0); lv_obj_set_style_radius(c, 10, LV_STATE_PRESSED);
        lv_obj_t *t = kui_label(c, n->title[0] ? n->title : "无标题", &kobi_font_b12, T.on_surface);
        lv_label_set_long_mode(t, LV_LABEL_LONG_DOT); lv_obj_set_width(t, pin ? 256 : 276); lv_obj_set_pos(t, 13, pin ? 11 : 10);
        if (pin) { lv_obj_t *pi = kui_icon(c, "pinf", 14, T.primary); lv_obj_set_pos(pi, 274, 9); }
        char snip[200] = {0}; size_t L = 0; int nc = 0, nd = 0;
        for (int k = 0; k < n->nb && L < 150; k++) {
            if (n->b[k].check) { nc++; if (n->b[k].c) nd++; }
            L += snprintf(snip + L, sizeof snip - L, "%s%s ", n->b[k].check ? (n->b[k].c ? "☑ " : "☐ ") : "", n->b[k].v);
        }
        lv_obj_t *sl = kui_label(c, snip, &kobi_font_r11, T.on_surface_var);
        lv_label_set_long_mode(sl, LV_LABEL_LONG_DOT); lv_obj_set_size(sl, 277, 16); lv_obj_set_pos(sl, 11, pin ? 29 : 26);
        char meta[40]; kui_rel_time(n->ts, meta, sizeof meta);
        if (nc) { size_t ml = strlen(meta); snprintf(meta + ml, sizeof meta - ml, " · %d/%d", nd, nc); }
        lv_obj_t *ml = kui_label(c, meta, &kobi_font_b10, T.outline); lv_obj_set_pos(ml, 12, pin ? 46 : 43);
        lv_obj_add_event_cb(c, open_note, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)n->id);
        lv_obj_add_event_cb(c, long_note, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)n->id);
    }
    if (!shown) {
        lv_obj_t *e = kui_obj(s_list); lv_obj_set_size(e, lv_pct(100), 150);
        lv_obj_t *ic = kui_icon(e, s_q[0] ? "search" : "note", 24, T.on_surface_var); lv_obj_center(ic); lv_obj_set_style_image_opa(ic, 140, 0);
    }
    lv_obj_t *pad = kui_obj(s_list); lv_obj_set_size(pad, 10, 60);
}
static void search_done(const char *t, void *ud) { (void)ud; if (!t) return; snprintf(s_q, sizeof s_q, "%s", t); if (s_list) list_draw(); }
static void search_cb(lv_event_t *e) { (void)e; kui_keyboard_open("搜索便签", s_q, false, search_done, NULL); }
static void add_cb(lv_event_t *e) { (void)e; nav_go(&PAGE_NOTE_EDIT, (void *)0, VIA_SUB); }
static void notes_create(lv_obj_t *root, void *p)
{
    (void)p;
    notes_load();
    lv_obj_t *right;
    kui_bar(root, "便签", &right);
    kui_ibtn(right, "search", 20, IB_PLAIN, search_cb, NULL);
    s_list = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_row(s_list, 6, 0); lv_obj_set_style_pad_top(s_list, 2, 0);   /* 原型首卡 y=42 */
    list_draw();
    kui_fab(root, "add", add_cb, NULL);
}
static void notes_destroy(void) { s_list = NULL; }
const kui_page_def_t PAGE_NOTES = {"notes", notes_create, notes_destroy, false};

/* ---------------- 编辑 ---------------- */
static note_t s_ed; static bool s_fresh; static lv_obj_t *s_body; static int s_edit_k;
static void ed_draw(void);
static bool ed_empty(void) { if (s_ed.title[0]) return false; for (int k = 0; k < s_ed.nb; k++) if (s_ed.b[k].v && s_ed.b[k].v[0]) return false; return true; }
static void ed_save(void)
{
    int i = find(s_ed.id);
    if (ed_empty() && s_fresh) { if (i >= 0) { free_note(&N[i]); memmove(&N[i], &N[i + 1], sizeof(note_t) * (NN - i - 1)); NN--; notes_save(); } return; }
    s_ed.ts = now_t();
    note_t *dst = i >= 0 ? &N[i] : add_note();
    if (i >= 0) free_note(dst);
    *dst = s_ed;
    for (int k = 0; k < dst->nb; k++) dst->b[k].v = strdup(s_ed.b[k].v ? s_ed.b[k].v : "");
    notes_save();
}
static void ed_text_done(const char *t, void *ud)
{
    (void)ud;
    if (!t) { ed_draw(); return; }
    if (s_edit_k < 0) snprintf(s_ed.title, sizeof s_ed.title, "%s", t);
    else {
        free(s_ed.b[s_edit_k].v); s_ed.b[s_edit_k].v = strdup(t);
        if (!t[0] && s_ed.b[s_edit_k].check && s_ed.nb > 1) { memmove(&s_ed.b[s_edit_k], &s_ed.b[s_edit_k + 1], sizeof(blk_t) * (s_ed.nb - s_edit_k - 1)); s_ed.nb--; }
    }
    ed_save();
    if (s_body) ed_draw();
}
static void ed_edit(int k)
{
    s_edit_k = k;
    kui_keyboard_open(k < 0 ? "标题" : s_ed.b[k].check ? "待办事项" : "输入内容", k < 0 ? s_ed.title : s_ed.b[k].v, false, ed_text_done, NULL);
}
static void ed_click(lv_event_t *e) { ed_edit((int)(intptr_t)lv_event_get_user_data(e)); }
static void ed_check(lv_event_t *e) { int k = (int)(intptr_t)lv_event_get_user_data(e); s_ed.b[k].c = !s_ed.b[k].c; ed_save(); ed_draw(); }
static void ins_text(lv_event_t *e) { (void)e; if (s_ed.nb && !s_ed.b[s_ed.nb - 1].check && !s_ed.b[s_ed.nb - 1].v[0]) { ed_edit(s_ed.nb - 1); return; } if (s_ed.nb < MAXB) { s_ed.b[s_ed.nb++] = (blk_t){false, false, strdup("")}; ed_draw(); ed_edit(s_ed.nb - 1); } }
static void ins_check(lv_event_t *e) { (void)e; if (s_ed.nb < MAXB) { s_ed.b[s_ed.nb++] = (blk_t){true, false, strdup("")}; ed_draw(); ed_edit(s_ed.nb - 1); } }
static void del_note_yes(bool y, void *ud)
{
    (void)ud; if (!y) return;
    int i = find(s_ed.id);
    if (i >= 0) { free_note(&N[i]); memmove(&N[i], &N[i + 1], sizeof(note_t) * (NN - i - 1)); NN--; notes_save(); }
    for (int k = 0; k < s_ed.nb; k++) { free(s_ed.b[k].v); s_ed.b[k].v = NULL; }
    s_ed.nb = 0; s_ed.title[0] = 0; s_fresh = true;
    nav_back();
}
static void ed_menu_cb(int k, void *ud) { (void)ud; if (k == 0) kui_confirm("删除这条便签？", "", "删除", true, del_note_yes, NULL); }
static void ed_more(lv_event_t *e) { (void)e; static const char *l[] = {"删除便签"}, *i[] = {"del"}; kui_menu(170, 40, l, i, 1, 0, ed_menu_cb, NULL); }
static void ed_draw(void)
{
    lv_obj_clean(s_body);
    lv_obj_t *t = kui_label(s_body, s_ed.title[0] ? s_ed.title : "标题", &kobi_font_b16, T.on_surface);
    if (!s_ed.title[0]) lv_obj_set_style_text_opa(t, 140, 0);
    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_width(t, lv_pct(100));
    lv_obj_set_height(t, 31); lv_obj_set_style_pad_top(t, 5, 0);   /* r3.2：原型标题区 30.9 高 */
    lv_obj_add_event_cb(t, ed_click, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
    for (int k = 0; k < s_ed.nb; k++) {
        blk_t *b = &s_ed.b[k];
        if (b->check) {
            /* r3.2：原型待办行 32 高，勾选框 20 贴左（x=14），文字 x=46 */
            lv_obj_t *r = kui_obj(s_body); lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT); lv_obj_set_style_min_height(r, 32, 0);
            lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_column(r, 6, 0);
            lv_obj_t *cb = kui_ibtn(r, b->c ? "boxc" : "box", 20, IB_PLAIN, ed_check, (void *)(intptr_t)k);
            lv_obj_set_size(cb, 32, 32); lv_obj_set_style_margin_left(cb, -6, 0);
            if (b->c) { lv_obj_set_style_image_recolor(lv_obj_get_child(cb, 0), T.primary, 0); lv_obj_t *ck = kui_icon(cb, "check", 14, T.on_primary); lv_obj_center(ck); }
            lv_obj_t *l = kui_label(r, b->v[0] ? b->v : "待办事项", kui_font_body(), T.on_surface);   /* r4.0 字号设置 */
            lv_obj_set_flex_grow(l, 1); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
            if (b->c) { lv_obj_set_style_text_decor(l, LV_TEXT_DECOR_STRIKETHROUGH, 0); lv_obj_set_style_text_opa(l, 140, 0); }
            if (!b->v[0]) lv_obj_set_style_text_opa(l, 128, 0);
            lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(l, ed_click, LV_EVENT_CLICKED, (void *)(intptr_t)k);
        } else {
            lv_obj_t *l = kui_label(s_body, b->v[0] ? b->v : (k == 0 ? "输入内容" : "文字"), kui_font_body(), T.on_surface);
            lv_obj_set_width(l, lv_pct(100)); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
            lv_obj_set_style_text_line_space(l, 5, 0); lv_obj_set_style_pad_ver(l, 5, 0);
            if (!b->v[0]) lv_obj_set_style_text_opa(l, 128, 0);
            lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(l, ed_click, LV_EVENT_CLICKED, (void *)(intptr_t)k);
        }
    }
}
static void ed_create(lv_obj_t *root, void *p)
{
    notes_load();
    int id = (int)(intptr_t)p;
    int i = id ? find(id) : -1;
    memset(&s_ed, 0, sizeof s_ed);
    if (i >= 0) { s_ed = N[i]; for (int k = 0; k < s_ed.nb; k++) s_ed.b[k].v = strdup(N[i].b[k].v); s_fresh = false; }
    else { int mx = 0; for (int k = 0; k < NN; k++) if (N[k].id > mx) mx = N[k].id; s_ed.id = mx + 1; s_ed.b[0] = (blk_t){false, false, strdup("")}; s_ed.nb = 1; s_fresh = true; }
    lv_obj_t *right;
    kui_bar(root, "", &right);
    kui_ibtn(right, "text", 20, IB_PLAIN, ins_text, NULL);
    kui_ibtn(right, "addtask", 20, IB_PLAIN, ins_check, NULL);
    kui_ibtn(right, "more", 20, IB_PLAIN, ed_more, NULL);
    s_body = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(s_body, 14, 0); lv_obj_set_style_pad_row(s_body, 0, 0);
    ed_draw();
}
/* r4.0：字号设置改了，正在编辑的便签原地重排（不经 destroy，未保存的内容不丢） */
void notes_font_changed(void) { if (s_body) ed_draw(); }
static void ed_destroy(void) { ed_save(); for (int k = 0; k < s_ed.nb; k++) { free(s_ed.b[k].v); s_ed.b[k].v = NULL; } s_body = NULL; }
const kui_page_def_t PAGE_NOTE_EDIT = {"noteEdit", ed_create, ed_destroy, false};

/* ---------------- r3：跨页接口（网页管理、语音备忘、备份恢复） ---------------- */
char *notes_export_json(void) { notes_load(); return notes_json(); }
void notes_reload(void) { for (int i = 0; i < NN; i++) free_note(&N[i]); NN = 0; s_loaded = false; s_corrupt = false; notes_load(); }
bool notes_import_json(const char *json, int *count)
{
    cJSON *a = cJSON_Parse(json);
    if (!cJSON_IsArray(a)) { cJSON_Delete(a); return false; }
    notes_load();
    for (int i = 0; i < NN; i++) free_note(&N[i]);
    NN = 0; s_corrupt = false;
    notes_parse(a); cJSON_Delete(a);
    if (count) *count = NN;
    notes_save();
    return true;
}
int notes_add_text(const char *title, const char *text)
{
    notes_load();
    int mx = 0; for (int i = 0; i < NN; i++) if (N[i].id > mx) mx = N[i].id;
    note_t *n = add_note(); n->id = mx + 1; n->ts = now_t();
    snprintf(n->title, sizeof n->title, "%s", title && *title ? title : "语音备忘");
    n->b[0] = (blk_t){false, false, strdup(text ? text : "")}; n->nb = 1;
    notes_save();
    return n->id;
}
