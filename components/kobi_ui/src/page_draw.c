/* 画板（原型 draw / drawGallery）：平滑笔迹、橡皮、8 色、3 档粗细、逐笔撤销 / 重做、清空可撤销、草稿自动保存、
 * 作品管理（打开、删除）、保存后 Kobi 从侧边出现约 1.8 秒。数据：<数据目录>/draw_draft.json、arts.json */
#include "kui.h"
#include "kobi_r41.h"
#include "cJSON.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

extern void nav_back_cb(lv_event_t *e);
static const uint32_t COLORS[8] = {0x1F1B24, 0x6C5BA7, 0x3D7BD9, 0x2E9E7A, 0xF2A93B, 0xE5533D, 0xE86BA6, 0x8A5A2E};
static const float SIZES[3] = {2.5f, 6, 13};

typedef struct { uint8_t tool, color, size; int n; int16_t *xy; } stroke_t;   /* tool 0 笔 1 橡皮 2 清空标记 */
typedef struct { stroke_t *s; int n, cap; } strokes_t;
static strokes_t S, REDO;
static int s_art = -1;
static int s_tool, s_color, s_size = 1;
static bool s_loaded;

static void st_push(strokes_t *a, stroke_t s) { if (a->n == a->cap) { a->cap = a->cap ? a->cap * 2 : 32; a->s = (stroke_t *)realloc(a->s, sizeof(stroke_t) * a->cap); } a->s[a->n++] = s; }
static void st_clear(strokes_t *a) { for (int i = 0; i < a->n; i++) free(a->s[i].xy); a->n = 0; }

static cJSON *strokes_json(const strokes_t *a)
{
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < a->n; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "t", a->s[i].tool); cJSON_AddNumberToObject(o, "c", a->s[i].color); cJSON_AddNumberToObject(o, "s", a->s[i].size);
        cJSON *p = cJSON_AddArrayToObject(o, "p");
        for (int k = 0; k < a->s[i].n * 2; k++) cJSON_AddItemToArray(p, cJSON_CreateNumber(a->s[i].xy[k]));
        cJSON_AddItemToArray(arr, o);
    }
    return arr;
}
static void strokes_from(strokes_t *a, cJSON *arr)
{
    st_clear(a);
    cJSON *o;
    cJSON_ArrayForEach(o, arr) {
        stroke_t s = {0};
        cJSON *ft = cJSON_GetObjectItem(o, "t"), *fc = cJSON_GetObjectItem(o, "c"), *fs = cJSON_GetObjectItem(o, "s"), *p = cJSON_GetObjectItem(o, "p");
        if (!cJSON_IsNumber(ft) || !cJSON_IsNumber(fc) || !cJSON_IsNumber(fs) || !cJSON_IsArray(p)) continue;   /* 坏笔画跳过 */
        s.tool = ft->valueint; s.color = fc->valueint; s.size = fs->valueint;
        int n = cJSON_GetArraySize(p) / 2;
        s.n = n; s.xy = (int16_t *)malloc(sizeof(int16_t) * 2 * (n ? n : 1));
        for (int k = 0; k < n * 2; k++) s.xy[k] = (int16_t)cJSON_GetArrayItem(p, k)->valueint;
        st_push(a, s);
    }
}
/* r3：原子写 + 读失败回退 .bak；作品档读不出来时停止写回 */
static bool s_arts_corrupt;
static const char *base_of(const char *p) { const char *b = strrchr(p, '/'); return b ? b + 1 : p; }
static char *slurp(const char *p) { bool bad = false; char *s = kui_load_file(base_of(p), 4 * 1024 * 1024, &bad); if (bad && strstr(p, "arts.json")) s_arts_corrupt = true; return s; }
static bool spit(const char *p, const char *s)
{
    if (s_arts_corrupt && strstr(p, "arts.json")) { kui_toast("画作文件损坏，已停止保存以保护原档"); return false; }
    return kui_save_file(base_of(p), s);
}
static void draft_save(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "strokes", strokes_json(&S)); cJSON_AddNumberToObject(o, "art", s_art);
    char *t = cJSON_PrintUnformatted(o); cJSON_Delete(o);
    char p[96]; snprintf(p, sizeof p, "%s/draw_draft.json", hal_data_dir()); spit(p, t); free(t);
}
static void draft_load(void)
{
    if (s_loaded) return; s_loaded = true;
    char p[96]; snprintf(p, sizeof p, "%s/draw_draft.json", hal_data_dir());
    char *t = slurp(p); if (!t) return;
    cJSON *o = cJSON_Parse(t); free(t);
    if (o) { strokes_from(&S, cJSON_GetObjectItem(o, "strokes")); cJSON *a = cJSON_GetObjectItem(o, "art"); s_art = a ? a->valueint : -1; cJSON_Delete(o); }
}
static cJSON *arts_load(void)
{
    char p[96]; snprintf(p, sizeof p, "%s/arts.json", hal_data_dir());
    char *t = slurp(p); cJSON *a = t ? cJSON_Parse(t) : NULL; free(t);
    return a ? a : cJSON_CreateArray();
}
static bool arts_save(cJSON *a) { char p[96]; snprintf(p, sizeof p, "%s/arts.json", hal_data_dir()); char *t = cJSON_PrintUnformatted(a); bool ok = t && spit(p, t); free(t); return ok; }

/* ---------- 渲染笔迹 ---------- */
static void render_stroke(lv_layer_t *layer, const stroke_t *s, float k)
{
    if (s->tool == 2 || s->n == 0) return;
    lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d);
    d.color = s->tool == 1 ? lv_color_white() : lv_color_hex(COLORS[s->color & 7]);
    d.width = (int32_t)fmaxf(1, SIZES[s->size % 3] * k);
    d.round_start = 1; d.round_end = 1;
    if (s->n == 1) { d.p1.x = s->xy[0] * k; d.p1.y = s->xy[1] * k; d.p2.x = d.p1.x + .1f; d.p2.y = d.p1.y; lv_draw_line(layer, &d); return; }
    /* 二次曲线平滑：经过相邻点中点，控制点为原始点 */
    float px = s->xy[0], py = s->xy[1];
    for (int i = 1; i < s->n; i++) {
        float cx = s->xy[2 * (i - 1)], cy = s->xy[2 * (i - 1) + 1];
        float ex = i < s->n - 1 ? (s->xy[2 * i] + s->xy[2 * i + 2]) / 2.f : s->xy[2 * i];
        float ey = i < s->n - 1 ? (s->xy[2 * i + 1] + s->xy[2 * i + 3]) / 2.f : s->xy[2 * i + 1];
        if (i == 1) { cx = px; cy = py; }
        for (int t = 1; t <= 4; t++) {
            float u = t / 4.f, a = (1 - u) * (1 - u), b = 2 * (1 - u) * u, c = u * u;
            float x = a * px + b * cx + c * ex, y = a * py + b * cy + c * ey;
            d.p1.x = px * k; d.p1.y = py * k; d.p2.x = x * k; d.p2.y = y * k;
            if (t > 1 || i > 0) lv_draw_line(layer, &d);
            px = x; py = y;
        }
    }
}
static void render_all(lv_obj_t *canvas, const strokes_t *a, float k)
{
    lv_canvas_fill_bg(canvas, lv_color_white(), LV_OPA_COVER);
    int start = 0;
    for (int i = 0; i < a->n; i++) if (a->s[i].tool == 2) start = i + 1;   /* 清空标记之前的不画 */
    lv_layer_t layer; lv_canvas_init_layer(canvas, &layer);
    for (int i = start; i < a->n; i++) render_stroke(&layer, &a->s[i], k);
    lv_canvas_finish_layer(canvas, &layer);
}

/* ---------- 画板页 ---------- */
static lv_obj_t *s_cv, *s_tools, *s_undo, *s_redo;
static void *s_cvbuf;
static stroke_t s_cur; static int s_curcap; static bool s_drawing;
static kobi_t *s_k; static lv_timer_t *s_kt; static float s_kp; static int s_kphase;
static void tools_draw(void);
static void upd_btns(void)
{
    if (S.n) lv_obj_remove_state(s_undo, LV_STATE_DISABLED); else lv_obj_add_state(s_undo, LV_STATE_DISABLED);
    if (REDO.n) lv_obj_remove_state(s_redo, LV_STATE_DISABLED); else lv_obj_add_state(s_redo, LV_STATE_DISABLED);
}
static void cv_ev(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
    if (c == LV_EVENT_PRESSED) {
        s_drawing = true; s_cur = (stroke_t){(uint8_t)s_tool, (uint8_t)s_color, (uint8_t)s_size, 0, NULL};
        s_curcap = 64; s_cur.xy = (int16_t *)malloc(sizeof(int16_t) * 2 * s_curcap);
        s_cur.xy[0] = p.x; s_cur.xy[1] = p.y; s_cur.n = 1;
    } else if (c == LV_EVENT_PRESSING && s_drawing) {
        int16_t lx = s_cur.xy[2 * s_cur.n - 2], ly = s_cur.xy[2 * s_cur.n - 1];
        if (abs(p.x - lx) + abs(p.y - ly) < 2) return;
        if (s_cur.n == s_curcap) { s_curcap *= 2; s_cur.xy = (int16_t *)realloc(s_cur.xy, sizeof(int16_t) * 2 * s_curcap); }
        s_cur.xy[2 * s_cur.n] = p.x; s_cur.xy[2 * s_cur.n + 1] = p.y; s_cur.n++;
        /* 增量绘制最后一段 */
        lv_layer_t layer; lv_canvas_init_layer(s_cv, &layer);
        lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d);
        d.color = s_tool == 1 ? lv_color_white() : lv_color_hex(COLORS[s_color]);
        d.width = (int32_t)SIZES[s_size]; d.round_start = d.round_end = 1;
        d.p1.x = lx; d.p1.y = ly; d.p2.x = p.x; d.p2.y = p.y;
        lv_draw_line(&layer, &d);
        lv_canvas_finish_layer(s_cv, &layer);
    } else if ((c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) && s_drawing) {
        s_drawing = false;
        st_push(&S, s_cur); st_clear(&REDO);
        render_all(s_cv, &S, 1);
        draft_save(); upd_btns();
    }
}
static void undo_cb(lv_event_t *e) { (void)e; if (!S.n) return; st_push(&REDO, S.s[--S.n]); render_all(s_cv, &S, 1); draft_save(); upd_btns(); }
static void redo_cb(lv_event_t *e) { (void)e; if (!REDO.n) return; st_push(&S, REDO.s[--REDO.n]); render_all(s_cv, &S, 1); draft_save(); upd_btns(); }
static void kobi_peek(lv_timer_t *t)
{
    (void)t;
    s_kp += .033f;
    float x;
    if (s_kp < .5f) x = 340 - 64 * (1 - powf(1 - s_kp / .5f, 3));
    else if (s_kp < 1.4f) { x = 276; if (s_kphase == 0) { s_kphase = 1; kobi_emote(s_k, "happy", 1000); } }
    else if (s_kp < 1.8f) x = 276 + 64 * powf((s_kp - 1.4f) / .4f, 2);
    else { lv_timer_delete(s_kt); s_kt = NULL; kobi_destroy(s_k); s_k = NULL; return; }
    kobi_set_pos(s_k, x, 120, 1);
}
static void save_cb(lv_event_t *e)
{
    (void)e;
    cJSON *arts = arts_load();
    cJSON *found = NULL, *o;
    cJSON_ArrayForEach(o, arts) if (cJSON_GetObjectItem(o, "id")->valueint == s_art) found = o;
    bool was_found = found != NULL;
    if (!found) {
        int mx = 0; cJSON_ArrayForEach(o, arts) if (cJSON_GetObjectItem(o, "id")->valueint > mx) mx = cJSON_GetObjectItem(o, "id")->valueint;
        s_art = mx + 1;
        found = cJSON_CreateObject(); cJSON_AddNumberToObject(found, "id", s_art); cJSON_AddItemToArray(arts, found);
    }
    struct tm tm; hal_time_now(&tm);
    cJSON_DeleteItemFromObject(found, "ts"); cJSON_AddNumberToObject(found, "ts", (double)mktime(&tm));
    cJSON_DeleteItemFromObject(found, "strokes"); cJSON_AddItemToObject(found, "strokes", strokes_json(&S));
    bool ok = arts_save(arts); cJSON_Delete(arts);
    /* r4.1（评审 2·画板）：写盘成功才说「已保存」并播放 Kobi 探头；失败保留草稿（画布与 draw_draft 都不动），作品编号不占用 */
    if (!ok) { if (!was_found) s_art = -1; draft_save(); kui_toast("保存失败，草稿已保留"); return; }
    draft_save();
    kui_toast("已保存到作品");
    if (!s_k) { s_k = kobi_create(lv_obj_get_parent(s_cv), 96); s_kp = 0; s_kphase = 0; kobi_set_pos(s_k, 340, 120, 1); s_kt = lv_timer_create(kobi_peek, 33, NULL); }
}
static void clear_now(void) { stroke_t c = {2, 0, 0, 0, (int16_t *)malloc(4)}; st_push(&S, c); st_clear(&REDO); render_all(s_cv, &S, 1); draft_save(); upd_btns(); }
static void more_pick(int k, void *ud)
{
    (void)ud;
    if (k == 0) { st_clear(&S); st_clear(&REDO); s_art = -1; render_all(s_cv, &S, 1); draft_save(); upd_btns(); }
    else if (k == 1) clear_now();
    else nav_go(&PAGE_DRAW_GALLERY, NULL, VIA_SUB);
}
static void more_cb(lv_event_t *e) { (void)e; static const char *l[] = {"新画布", "清空（可撤销）", "作品管理"}, *i[] = {"add", "del", "palette"}; kui_menu(160, 44, l, i, 3, -1, more_pick, NULL); }
static void tool_cb(lv_event_t *e)
{
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (k < 2) s_tool = k;
    else if (k == 2) { s_color = (s_color + 1) % 8; s_tool = 0; }
    else s_size = k - 3;
    tools_draw();
}
static lv_obj_t *fb(lv_obj_t *p, const char *icon, lv_event_cb_t cb)
{
    lv_obj_t *b = kui_ibtn(p, icon, 20, IB_PLAIN, cb, NULL);
    lv_obj_set_style_bg_color(b, lv_color_hex(0xF1EDF7), 0); lv_obj_set_style_bg_opa(b, 235, 0);
    lv_obj_set_style_image_recolor(lv_obj_get_child(b, 0), lv_color_hex(0x3B3645), 0);
    lv_obj_set_style_opa(b, 102, LV_STATE_DISABLED);
    return b;
}
static void tools_draw(void)
{
    lv_obj_clean(s_tools);
    const lv_color_t ink = lv_color_hex(0x3B3645), sel = lv_color_hex(0xE3DAF7);
    #define TB(icon, k, on) do { lv_obj_t *b = kui_obj(s_tools); lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_size(b, 34, 34); lv_obj_set_style_radius(b, 17, 0); \
        if (on) { lv_obj_set_style_bg_color(b, sel, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0); lv_obj_set_style_radius(b, 12, 0); } \
        lv_obj_add_event_cb(b, tool_cb, LV_EVENT_CLICKED, (void *)(intptr_t)(k)); last = b; if (icon) { lv_obj_t *ic = kui_icon(b, icon, 18, ink); lv_obj_center(ic); } } while (0)
    lv_obj_t *last;
    TB("brush", 0, s_tool == 0); TB("eraser", 1, s_tool == 1);
    lv_obj_t *sep = kui_obj(s_tools); lv_obj_set_size(sep, 1, 20); lv_obj_set_style_bg_color(sep, lv_color_hex(0xD5CEE0), 0); lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
    TB(NULL, 2, false);
    lv_obj_t *dot = kui_obj(last); lv_obj_set_size(dot, 20, 20); lv_obj_center(dot); lv_obj_set_style_radius(dot, 10, 0);
    lv_obj_set_style_bg_color(dot, lv_color_hex(COLORS[s_color]), 0); lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(dot, 2, 0); lv_obj_set_style_border_color(dot, lv_color_white(), 0);
    sep = kui_obj(s_tools); lv_obj_set_size(sep, 1, 20); lv_obj_set_style_bg_color(sep, lv_color_hex(0xD5CEE0), 0); lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
    for (int i = 0; i < 3; i++) {
        TB(NULL, 3 + i, s_size == i);
        lv_obj_t *d = kui_obj(last); lv_obj_set_size(d, 4 + i * 4, 4 + i * 4); lv_obj_center(d); lv_obj_set_style_radius(d, 8, 0);
        lv_obj_set_style_bg_color(d, ink, 0); lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    }
    #undef TB
}
static void draw_create(lv_obj_t *root, void *param)
{
    draft_load();
    if (param) {
        int id = (int)(intptr_t)param;
        cJSON *arts = arts_load(), *o;
        cJSON_ArrayForEach(o, arts) if (cJSON_GetObjectItem(o, "id")->valueint == id) { strokes_from(&S, cJSON_GetObjectItem(o, "strokes")); s_art = id; st_clear(&REDO); }
        cJSON_Delete(arts);
    }
    lv_obj_set_style_bg_color(root, lv_color_white(), 0);
    s_cvbuf = lv_malloc(LV_CANVAS_BUF_SIZE(320, 240, 16, LV_DRAW_BUF_STRIDE_ALIGN));
    s_cv = lv_canvas_create(root);
    lv_canvas_set_buffer(s_cv, s_cvbuf, 320, 240, LV_COLOR_FORMAT_RGB565);
    lv_obj_add_flag(s_cv, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_cv, cv_ev, LV_EVENT_PRESSED, NULL); lv_obj_add_event_cb(s_cv, cv_ev, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_cv, cv_ev, LV_EVENT_RELEASED, NULL); lv_obj_add_event_cb(s_cv, cv_ev, LV_EVENT_PRESS_LOST, NULL);
    render_all(s_cv, &S, 1);
    lv_obj_t *top = kui_obj(root); lv_obj_set_pos(top, 4, 4); lv_obj_set_size(top, 312, 36);
    lv_obj_t *bk = fb(top, "back", nav_back_cb); lv_obj_set_pos(bk, 0, 0);
    s_undo = fb(top, "undo", undo_cb); lv_obj_set_pos(s_undo, 312 - 4 * 38, 0);
    s_redo = fb(top, "redo", redo_cb); lv_obj_set_pos(s_redo, 312 - 3 * 38, 0);
    lv_obj_t *sv = fb(top, "save", save_cb); lv_obj_set_pos(sv, 312 - 2 * 38, 0);
    lv_obj_t *mr = fb(top, "more", more_cb); lv_obj_set_pos(mr, 312 - 38, 0);
    s_tools = kui_obj(root);
    lv_obj_set_size(s_tools, LV_SIZE_CONTENT, 40);
    lv_obj_align(s_tools, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_style_radius(s_tools, 22, 0); lv_obj_set_style_bg_color(s_tools, lv_color_hex(0xF1EDF7), 0); lv_obj_set_style_bg_opa(s_tools, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(s_tools, 3, 0); lv_obj_set_style_pad_column(s_tools, 2, 0);
    lv_obj_set_flex_flow(s_tools, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(s_tools, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    tools_draw(); upd_btns();
}
static void draw_destroy(void)
{
    draft_save();
    if (s_kt) { lv_timer_delete(s_kt); s_kt = NULL; }
    if (s_k) { kobi_destroy(s_k); s_k = NULL; }
    s_cv = NULL;
    lv_free(s_cvbuf); s_cvbuf = NULL;
}
const kui_page_def_t PAGE_DRAW = {"draw", draw_create, draw_destroy, false};

/* ---------- 作品管理 ----------
 * r4.1（评审 2·画板与作品集）：最新的排最前；不再只显示前 24 幅 —— 卡片一次建好，缩略图每 40 ms 画 6 幅（分批，不卡界面）；
 * 缩略图缓冲用完即可随页面释放。 */
#define GAL_MAX 200
static lv_obj_t *s_gl; static void **s_thumbs; static int s_nthumb; static int s_sel_art;
static lv_obj_t **s_gcv; static int *s_gid; static int s_gn, s_gnext; static lv_timer_t *s_gt;
static void gal_draw(void);
static void open_art(lv_event_t *e) { s_art = (int)(intptr_t)lv_event_get_user_data(e); cJSON *arts = arts_load(), *o; cJSON_ArrayForEach(o, arts) if (cJSON_GetObjectItem(o, "id")->valueint == s_art) { strokes_from(&S, cJSON_GetObjectItem(o, "strokes")); st_clear(&REDO); } cJSON_Delete(arts); draft_save(); nav_back(); }
static void del_yes(bool y, void *ud)
{
    (void)ud; if (!y) return;
    cJSON *arts = arts_load(); int i = 0, idx = -1; cJSON *o;
    cJSON_ArrayForEach(o, arts) { if (cJSON_GetObjectItem(o, "id")->valueint == s_sel_art) idx = i; i++; }
    if (idx >= 0) cJSON_DeleteItemFromArray(arts, idx);
    if (!arts_save(arts)) { cJSON_Delete(arts); kui_toast("删除失败，作品仍在"); return; }
    cJSON_Delete(arts);
    if (s_art == s_sel_art) s_art = -1;
    gal_draw();
}
static void long_art(lv_event_t *e) { s_sel_art = (int)(intptr_t)lv_event_get_user_data(e); kui_confirm("删除这幅作品？", "", "删除", true, del_yes, NULL); }
static void new_cb(lv_event_t *e) { (void)e; st_clear(&S); st_clear(&REDO); s_art = -1; draft_save(); nav_back(); }
static void gal_free(void)
{
    if (s_gt) { lv_timer_delete(s_gt); s_gt = NULL; }
    for (int i = 0; i < s_nthumb; i++) lv_free(s_thumbs[i]);
    free(s_thumbs); s_thumbs = NULL; s_nthumb = 0; free(s_gcv); s_gcv = NULL; free(s_gid); s_gid = NULL; s_gn = s_gnext = 0;
}
static void gal_batch(lv_timer_t *t)
{
    (void)t;
    if (!s_gl || s_gnext >= s_gn) { if (s_gt) { lv_timer_delete(s_gt); s_gt = NULL; } return; }
    cJSON *arts = arts_load(); strokes_t tmp = {0};
    for (int k = 0; k < 6 && s_gnext < s_gn; k++, s_gnext++) {
        cJSON *o, *hit = NULL; cJSON_ArrayForEach(o, arts) if (cJSON_GetObjectItem(o, "id")->valueint == s_gid[s_gnext]) hit = o;
        void *buf = lv_malloc(LV_CANVAS_BUF_SIZE(80, 60, 16, LV_DRAW_BUF_STRIDE_ALIGN)); if (!buf) break;
        s_thumbs[s_nthumb++] = buf;
        lv_canvas_set_buffer(s_gcv[s_gnext], buf, 80, 60, LV_COLOR_FORMAT_RGB565);
        strokes_from(&tmp, hit ? cJSON_GetObjectItem(hit, "strokes") : NULL);
        render_all(s_gcv[s_gnext], &tmp, .25f);
    }
    st_clear(&tmp); free(tmp.s); cJSON_Delete(arts);
}
static void gal_draw(void)
{
    if (s_gt) { lv_timer_delete(s_gt); s_gt = NULL; }
    lv_obj_clean(s_gl);   /* 先删画布对象，再释放它们的缓冲 */
    gal_free();
    cJSON *arts = arts_load(), *o;
    /* 先对全部作品按时间排序，再取最新的 GAL_MAX 幅（之前先截前 GAL_MAX 个再排，超过上限时会丢掉最新的） */
    int na = cJSON_GetArraySize(arts);
    int *order = malloc(sizeof(int) * (na ? na : 1)); int n = order ? arts_order(arts, order, na) : 0;
    if (n > GAL_MAX) n = GAL_MAX;
    s_thumbs = calloc(n ? n : 1, sizeof *s_thumbs); s_gcv = calloc(n ? n : 1, sizeof *s_gcv); s_gid = calloc(n ? n : 1, sizeof *s_gid);
    if (!s_thumbs || !s_gcv || !s_gid) n = 0;
    for (int k = 0; k < n; k++) {
        o = cJSON_GetArrayItem(arts, order[k]);
        int id = cJSON_GetObjectItem(o, "id")->valueint;
        lv_obj_t *c = kui_obj(s_gl); lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(c, 92, 84);
        lv_obj_set_style_radius(c, 14, 0); lv_obj_set_style_bg_color(c, T.sc_low, 0); lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_all(c, 6, 0);
        lv_obj_t *cv = lv_canvas_create(c); lv_obj_set_size(cv, 80, 60);
        lv_obj_set_style_radius(cv, 8, 0); lv_obj_set_style_clip_corner(cv, true, 0);
        s_gcv[k] = cv; s_gid[k] = id;
        char b[32]; cJSON *ts = cJSON_GetObjectItem(o, "ts"); kui_rel_time(ts ? (time_t)ts->valuedouble : 0, b, sizeof b);
        lv_obj_t *l = kui_label(c, b, &kobi_font_r11, T.on_surface_var); lv_obj_align(l, LV_ALIGN_BOTTOM_LEFT, 0, 2);
        lv_obj_add_event_cb(c, open_art, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)id);
        lv_obj_add_event_cb(c, long_art, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)id);
    }
    s_gn = n; s_gnext = 0; free(order);
    cJSON_Delete(arts);
    if (n) { gal_batch(NULL); if (s_gnext < s_gn) s_gt = lv_timer_create(gal_batch, 40, NULL); }
    else { lv_obj_t *e = kui_obj(s_gl); lv_obj_set_size(e, 296, 150); lv_obj_t *i = kui_icon(e, "palette", 24, T.on_surface_var); lv_obj_center(i); lv_obj_set_style_image_opa(i, 140, 0); }
}
#if defined(KOBI_SIM)
int draw_debug_gallery(int *first_id, int *last_id) { if (first_id) *first_id = s_gn ? s_gid[0] : -1; if (last_id) *last_id = s_gn ? s_gid[s_gn - 1] : -1; return s_gn; }
int draw_debug_thumbs(void) { return s_nthumb; }
void draw_debug_open(int k) { if (k >= 0 && k < s_gn) { lv_obj_t *c = lv_obj_get_parent(s_gcv[k]); lv_obj_send_event(c, LV_EVENT_SHORT_CLICKED, NULL); } }
int draw_debug_art(void) { return s_art; }
int draw_debug_strokes(void) { return S.n; }
bool draw_debug_peek(void) { return s_k != NULL; }
void draw_debug_save(void) { save_cb(NULL); }
void draw_debug_new(void) { more_pick(0, NULL); }   /* 与「更多 → 新画」同一函数 */
int draw_debug_y0(void) { return S.n && S.s[0].n && S.s[0].xy ? S.s[0].xy[1] : -1; }   /* 画布第一笔起点 y（核对打开的是哪一幅） */
#endif
static void gal_create(lv_obj_t *root, void *p)
{
    (void)p;
    lv_obj_t *right;
    kui_bar(root, "作品", &right);
    kui_ibtn(right, "add", 20, IB_PLAIN, new_cb, NULL);
    s_gl = kui_scroll_body(root, 40);
    lv_obj_set_flex_flow(s_gl, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(s_gl, 8, 0); lv_obj_set_style_pad_row(s_gl, 8, 0); lv_obj_set_style_pad_hor(s_gl, 12, 0);
    gal_draw();
}
static void gal_destroy(void) { if (s_gt) { lv_timer_delete(s_gt); s_gt = NULL; } lv_obj_clean(s_gl); gal_free(); s_gl = NULL; }
const kui_page_def_t PAGE_DRAW_GALLERY = {"drawGallery", gal_create, gal_destroy, false};

/* r3：网页管理导出画作（笔画 JSON，浏览器端渲染成 SVG/PNG） */
char *draw_export_json(void) { cJSON *a = arts_load(); char *t = cJSON_PrintUnformatted(a); cJSON_Delete(a); return t; }
void draw_reload(void) { s_loaded = false; s_arts_corrupt = false; }
