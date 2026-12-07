/* 计算器（高一数学）：基础 / 科学 / 一元二次三页左右滑；精确值 + 小数（点结果切换）；Ans；DEG/RAD；出错只显示「错误」；
 * 退出后保留表达式。表达式为线性文本显示（原型的分式/上标数学排版未移植，见 NOTES）。 */
#include "kui.h"
#include "kobi_calc.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
extern void nav_back_cb(lv_event_t *e);

static char s_expr[200];
static calc_val_t s_ans;          /* Ans 保留精确形式（如 √2），继续运算仍是精确值 */
static bool s_deg = true, s_show_dec, s_done;
static int s_pg;
static calc_val_t s_res; static bool s_res_ok;
static char s_qa[24] = "1", s_qb[24] = "-3", s_qc[24] = "2"; static int s_qf;

static lv_obj_t *s_root, *s_track, *s_dots, *s_el, *s_rl, *s_dl, *s_degb, *s_qfld[3], *s_qres;

static void draw_disp(void)
{
    if (!s_el) return;
    lv_label_set_text(s_el, s_done ? s_expr : "");
    char ex[64] = "", de[64] = "";
    calc_val_t v;
    bool ok = s_expr[0] && calc_eval_x(s_expr, s_deg, &s_ans, &v);
    if (s_done) {
        if (!s_res_ok) { lv_label_set_text(s_rl, "错误"); lv_label_set_text(s_dl, ""); return; }
        bool has_dot = strchr(s_expr, '.') != NULL;   /* 输入里有小数点时优先显示小数（原型 present()） */
        calc_present(&s_res, has_dot, ex, sizeof ex, de, sizeof de);
        if (ex[0] && !s_show_dec && !has_dot) { lv_label_set_text(s_rl, ex); char b[80]; snprintf(b, sizeof b, "≈ %s", de); lv_label_set_text(s_dl, b); }
        else { lv_label_set_text(s_rl, de); lv_label_set_text(s_dl, ex[0] ? ex : ""); }
    } else {
        /* 实时预览 */
        if (ok) { calc_present(&v, false, ex, sizeof ex, de, sizeof de); char b[80]; snprintf(b, sizeof b, "= %s", ex[0] && !strchr(s_expr, '.') ? ex : de); lv_label_set_text(s_dl, b); }
        else lv_label_set_text(s_dl, "");
        lv_label_set_text(s_rl, s_expr[0] ? s_expr : "0");
    }
}
static void append(const char *t)
{
    if (s_done) {
        bool op = !strcmp(t, "+") || !strcmp(t, "−") || !strcmp(t, "×") || !strcmp(t, "÷") || !strcmp(t, "^") || !strcmp(t, "²");
        s_expr[0] = 0;
        if (op && s_res_ok) snprintf(s_expr, sizeof s_expr, "Ans");
        s_done = false;
    }
    if (strlen(s_expr) + strlen(t) < sizeof s_expr - 1) strcat(s_expr, t);
    draw_disp();
}
static void bksp(void)
{
    if (s_done) { s_done = false; }
    size_t n = strlen(s_expr);
    static const char *tok[] = {"sin⁻¹(", "cos⁻¹(", "tan⁻¹(", "sin(", "cos(", "tan(", "log(", "root(", "lg(", "ln(", "e^(", "Ans", "√(", "10^(", NULL};
    for (int i = 0; tok[i]; i++) { size_t l = strlen(tok[i]); if (n >= l && !strcmp(s_expr + n - l, tok[i])) { s_expr[n - l] = 0; draw_disp(); return; } }
    if (n) { do { n--; } while (n && (s_expr[n] & 0xC0) == 0x80); s_expr[n] = 0; }
    draw_disp();
}
static void equals(void)
{
    if (!s_expr[0]) return;
    s_res_ok = calc_eval_x(s_expr, s_deg, &s_ans, &s_res);
    if (s_res_ok) s_ans = s_res;
    s_done = true; s_show_dec = false;
    draw_disp();
}
static void key_cb(lv_event_t *e)
{
    const char *k = (const char *)lv_event_get_user_data(e);
    if (!strcmp(k, "AC")) { s_expr[0] = 0; s_done = false; draw_disp(); }
    else if (!strcmp(k, "⌫")) bksp();
    else if (!strcmp(k, "=")) equals();
    else if (!strcmp(k, "±") || !strcmp(k, "1/x")) {
        /* 第 1 节：±（变号）与 1/x（倒数）作用于末尾操作数，再按一次还原；算完结果后作用于整个算式 */
        int kind = k[0] == '1';
        if (s_done) { if (s_res_ok && calc_toggle_whole(s_expr, sizeof s_expr, kind)) equals(); }
        else if (!calc_toggle(s_expr, sizeof s_expr, kind) && !kind) append("−");
        draw_disp();
    }
    else if (!strcmp(k, "x²")) append("²");
    else if (!strcmp(k, "|x|")) append("|");
    else if (!strcmp(k, "xʸ")) append("^");
    else if (!strcmp(k, "√")) append("√(");
    else if (!strcmp(k, "ⁿ√x")) append("root(");
    else if (!strcmp(k, "lg") || !strcmp(k, "ln") || !strcmp(k, "sin") || !strcmp(k, "cos") || !strcmp(k, "tan") || !strcmp(k, "sin⁻¹") || !strcmp(k, "cos⁻¹") || !strcmp(k, "tan⁻¹")) { char b[24]; snprintf(b, sizeof b, "%s(", k); append(b); }
    else if (!strcmp(k, "logₐb")) append("log(");
    else if (!strcmp(k, "eˣ")) append("e^(");
    else if (!strcmp(k, "10ˣ")) append("10^(");
    else append(k);
}
static void res_cb(lv_event_t *e) { (void)e; if (s_done) { s_show_dec = !s_show_dec; draw_disp(); } }
static void deg_cb(lv_event_t *e) { (void)e; s_deg = !s_deg; lv_label_set_text(lv_obj_get_child(s_degb, 0), s_deg ? "DEG" : "RAD"); if (s_done) equals(); else draw_disp(); }

typedef enum { K_NUM, K_FN, K_OP, K_AC, K_EQ } kt_t;
static void mkkey(lv_obj_t *p, const char *t, kt_t kt, int w, int h)
{
    lv_obj_t *b = kui_obj(p); lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, h / 2, 0); lv_obj_set_style_radius(b, 8, LV_STATE_PRESSED);
    lv_color_t bg = kt == K_NUM ? T.sc_highest : kt == K_FN ? T.sc_high : kt == K_OP ? T.secondary_c : kt == K_AC ? T.tertiary_c : T.primary;
    lv_color_t fg = kt == K_OP ? T.on_secondary_c : kt == K_AC ? T.on_tertiary_c : kt == K_EQ ? T.on_primary : T.on_surface;
    lv_obj_set_style_bg_color(b, bg, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_mix(fg, bg, 30), LV_STATE_PRESSED);
    if (!strcmp(t, "⌫")) { lv_obj_t *i = kui_icon(b, "bksp", 20, fg); lv_obj_center(i); }
    else { lv_obj_t *l = kui_label(b, t, kt == K_NUM ? &kobi_font_r16 : (kt == K_OP || kt == K_EQ) ? &kobi_font_r20 : &kobi_font_r12, fg); if (kt == K_AC) lv_obj_set_style_text_font(l, &kobi_font_b14, 0); lv_obj_center(l); }
    lv_obj_add_event_cb(b, key_cb, LV_EVENT_CLICKED, (void *)t);
}
static lv_obj_t *grid(lv_obj_t *parent, int x)
{
    lv_obj_t *g = kui_obj(parent);
    lv_obj_set_pos(g, x + 8, 66); lv_obj_set_size(g, 304, 170);
    lv_obj_add_flag(g, LV_OBJ_FLAG_EVENT_BUBBLE);
    return g;
}
/* r3.2：按原型量尺逐键定位（原型键高 31.4、行距 34.4、列距 4，小数像素四舍五入到行的上下边） */
static void grid_place(lv_obj_t *g, int cols, int kw)
{
    uint32_t n = lv_obj_get_child_count(g);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *b = lv_obj_get_child(g, i);
        int r = i / cols, c = i % cols;
        int y0 = (int)(34.4f * r + .5f), y1 = (int)(34.4f * r + 31.4f + .5f);
        lv_obj_set_pos(b, c * (kw + 4), y0); lv_obj_set_size(b, kw, y1 - y0);
        lv_obj_set_style_radius(b, (y1 - y0) / 2 + 1, 0);
    }
}

/* ---------- 一元二次 ---------- */
static void quad_draw(void);
static void qfield_cb(lv_event_t *e) { s_qf = (int)(intptr_t)lv_event_get_user_data(e); quad_draw(); }
static void qkey(lv_event_t *e)
{
    const char *k = (const char *)lv_event_get_user_data(e);
    char *f = s_qf == 0 ? s_qa : s_qf == 1 ? s_qb : s_qc;
    size_t n = strlen(f);
    if (!strcmp(k, "C")) f[0] = 0;
    else if (!strcmp(k, "⌫")) { if (n) f[n - 1] = 0; }
    else if (!strcmp(k, "±")) { if (f[0] == '-') memmove(f, f + 1, n); else if (n < 22) { memmove(f + 1, f, n + 1); f[0] = '-'; } }
    else if (!strcmp(k, "›")) s_qf = (s_qf + 1) % 3;
    else if (n < 20) strcat(f, k);
    quad_draw();
}
static void quad_draw(void)
{
    if (!s_qres) return;
    const char *vals[3] = {s_qa, s_qb, s_qc};
    for (int i = 0; i < 3; i++) {
        lv_label_set_text(lv_obj_get_child(s_qfld[i], 0), vals[i][0] ? vals[i] : " ");
        lv_obj_set_style_border_width(s_qfld[i], i == s_qf ? 2 : 0, 0);
        lv_obj_set_style_bg_color(s_qfld[i], i == s_qf ? T.primary_c : T.sc_high, 0);
    }
    lv_obj_clean(s_qres);
    char line[96];
    #define ROW(k, v) do { lv_obj_t *r = kui_obj(s_qres); lv_obj_set_size(r, lv_pct(100), 20); \
        lv_obj_t *kl = kui_label(r, k, &kobi_font_b12, T.primary); lv_obj_align(kl, LV_ALIGN_LEFT_MID, 0, 0); \
        lv_obj_t *vl = kui_label(r, v, F_BODY_S, T.on_surface); lv_obj_align(vl, LV_ALIGN_LEFT_MID, 40, 0); lv_label_set_long_mode(vl, LV_LABEL_LONG_DOT); lv_obj_set_width(vl, 160); } while (0)
    if (!s_qa[0] || !s_qb[0] || !s_qc[0]) { ROW("", "请输入 a、b、c"); return; }
    calc_quadx_t q;
    int n = calc_quad_x(s_qa, s_qb, s_qc, &q);   /* 有理系数 → 精确根（如 (3−√5)/2） */
    if (n == -2) { ROW("", "系数请输入整数、小数或分数"); return; }
    if (n < 0) { ROW("", "a 不能为 0"); return; }
    if (n == 2) { ROW("x₁", q.s_x1); ROW("x₂", q.s_x2); }
    else if (n == 1) { ROW("x", q.s_x1); }
    else ROW("x", "无实数根");
    ROW("Δ", q.s_delta);
    snprintf(line, sizeof line, "(%s, %s)", q.s_axis, q.s_vy); ROW("顶点", line);
    bool up = s_qa[0] != '-' && strncmp(s_qa, "−", 3);
    if (n == 2) {
        char in[96], out[96]; snprintf(in, sizeof in, "%s < x < %s", q.s_x1, q.s_x2); snprintf(out, sizeof out, "x < %s 或 x > %s", q.s_x1, q.s_x2);
        ROW(">0", up ? out : in); ROW("<0", up ? in : out);
    } else if (n == 1) { snprintf(line, sizeof line, "x ≠ %s", q.s_x1); ROW(">0", up ? line : "∅"); ROW("<0", up ? "∅" : line); }
    else { ROW(">0", up ? "R" : "∅"); ROW("<0", up ? "∅" : "R"); }
    #undef ROW
}
static void quad_build(lv_obj_t *pg)
{
    lv_obj_t *eq = kui_obj(pg); lv_obj_set_pos(eq, 40, 28); lv_obj_set_size(eq, 272, 34);
    lv_obj_set_flex_flow(eq, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(eq, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(eq, 4, 0);
    const char *suf[] = {"x² +", "x +", "= 0"};
    for (int i = 0; i < 3; i++) {
        s_qfld[i] = kui_obj(eq); lv_obj_add_flag(s_qfld[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(s_qfld[i], LV_SIZE_CONTENT, 30); lv_obj_set_style_min_width(s_qfld[i], 30, 0);
        lv_obj_set_style_radius(s_qfld[i], 10, 0); lv_obj_set_style_bg_opa(s_qfld[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(s_qfld[i], T.primary, 0); lv_obj_set_style_pad_hor(s_qfld[i], 6, 0);
        lv_obj_t *l = kui_label(s_qfld[i], "", &kobi_font_d22, T.on_surface); lv_obj_center(l);
        lv_obj_add_event_cb(s_qfld[i], qfield_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        kui_label(eq, suf[i], F_BODY_L, T.on_surface);
    }
    s_qres = kui_obj(pg); lv_obj_set_pos(s_qres, 8, 66); lv_obj_set_size(s_qres, 128, 170);
    lv_obj_set_style_radius(s_qres, 16, 0); lv_obj_set_style_bg_color(s_qres, T.sc_low, 0); lv_obj_set_style_bg_opa(s_qres, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(s_qres, 8, 0); lv_obj_set_flex_flow(s_qres, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(s_qres, 4, 0);
    lv_obj_t *kp = kui_obj(pg); lv_obj_set_pos(kp, 140, 66); lv_obj_set_size(kp, 172, 170);
    lv_obj_set_flex_flow(kp, LV_FLEX_FLOW_ROW_WRAP); lv_obj_set_style_pad_column(kp, 4, 0); lv_obj_set_style_pad_row(kp, 4, 0);
    static const char *K[] = {"7", "8", "9", "⌫", "4", "5", "6", "±", "1", "2", "3", "/", "0", ".", "C", "›"};
    for (int i = 0; i < 16; i++) {
        lv_obj_t *b = kui_obj(kp); lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(b, 40, 39); lv_obj_set_style_radius(b, 20, 0); lv_obj_set_style_radius(b, 8, LV_STATE_PRESSED);
        bool c = !strcmp(K[i], "C"), nx = !strcmp(K[i], "›");
        lv_color_t bg = c ? T.tertiary_c : nx ? T.primary : T.sc_highest, fg = c ? T.on_tertiary_c : nx ? T.on_primary : T.on_surface;
        lv_obj_set_style_bg_color(b, bg, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        if (!strcmp(K[i], "⌫")) { lv_obj_t *ic = kui_icon(b, "bksp", 18, fg); lv_obj_center(ic); }
        else if (nx) { lv_obj_t *ic = kui_icon(b, "chev", 18, fg); lv_obj_center(ic); }
        else { lv_obj_t *l = kui_label(b, K[i], c ? &kobi_font_b14 : &kobi_font_r13, fg); lv_obj_center(l); }
        lv_obj_add_event_cb(b, qkey, LV_EVENT_CLICKED, (void *)K[i]);
    }
    quad_draw();
}

/* ---------- 翻页 ---------- */
static void dots_draw(void)
{
    lv_obj_clean(s_dots);
    for (int i = 0; i < 3; i++) { lv_obj_t *d = kui_obj(s_dots); lv_obj_set_size(d, i == s_pg ? 14 : 5, 5); lv_obj_set_style_radius(d, 3, 0);
        lv_obj_set_style_bg_color(d, i == s_pg ? T.primary : T.outline_var, 0); lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0); }
    bool disp = s_pg < 2;
    lv_obj_t *objs[] = {s_el, s_rl, s_dl, s_degb};
    for (int i = 0; i < 4; i++) { if (disp) lv_obj_remove_flag(objs[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(objs[i], LV_OBJ_FLAG_HIDDEN); }
}
static void slide(void *o, int32_t v) { lv_obj_set_x((lv_obj_t *)o, v); }
static void go_page(int p)
{
    s_pg = LV_CLAMP(0, p, 2);
    lv_anim_t a; lv_anim_init(&a); lv_anim_set_var(&a, s_track); lv_anim_set_exec_cb(&a, slide);
    lv_anim_set_values(&a, lv_obj_get_x(s_track), -s_pg * 320); lv_anim_set_duration(&a, 300); lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
    dots_draw();
}
static lv_point_t s_p0;
static void swipe(lv_event_t *e)
{
    lv_indev_t *in = lv_indev_active(); if (!in) return;
    lv_point_t p; lv_indev_get_point(in, &p);
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) s_p0 = p;
    else if (c == LV_EVENT_RELEASED) { int dx = p.x - s_p0.x, dy = p.y - s_p0.y; if (LV_ABS(dx) > 50 && LV_ABS(dx) > LV_ABS(dy) * 2) go_page(s_pg + (dx < 0 ? 1 : -1)); }
}
static void create(lv_obj_t *root, void *param)
{
    s_root = root;
    if (param) s_pg = (int)(intptr_t)param - 1;
    lv_obj_t *bk = kui_ibtn(root, "back", 22, IB_PLAIN, nav_back_cb, NULL);
    lv_obj_set_pos(bk, 4, 2);
    s_dots = kui_obj(root); lv_obj_set_size(s_dots, 60, 6); lv_obj_align(s_dots, LV_ALIGN_TOP_MID, 0, 6);
    lv_obj_set_flex_flow(s_dots, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(s_dots, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_dots, 4, 0);
    /* 显示区 */
    s_el = kui_label(root, "", &kobi_font_r13, T.on_surface_var);
    lv_obj_set_width(s_el, 260); lv_obj_set_style_text_align(s_el, LV_TEXT_ALIGN_RIGHT, 0); lv_label_set_long_mode(s_el, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(s_el, 52, 14);
    s_rl = kui_label(root, "", &kobi_font_r26, T.on_surface);   /* 原型显示区约 26px */
    lv_label_set_long_mode(s_rl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_rl, 200); lv_obj_set_style_text_align(s_rl, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(s_rl, 112, 32);
    lv_obj_add_flag(s_rl, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_event_cb(s_rl, res_cb, LV_EVENT_CLICKED, NULL);
    s_dl = kui_label(root, "", F_BODY_M, T.primary); lv_obj_set_pos(s_dl, 60, 42);
    s_degb = kui_obj(root); lv_obj_add_flag(s_degb, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s_degb, 41, 22); lv_obj_set_pos(s_degb, 8, 40);
    lv_obj_set_style_radius(s_degb, 11, 0); lv_obj_set_style_bg_color(s_degb, T.primary_c, 0); lv_obj_set_style_bg_opa(s_degb, LV_OPA_COVER, 0);
    lv_obj_t *dl = kui_label(s_degb, s_deg ? "DEG" : "RAD", &kobi_font_b12, T.on_primary_c); lv_obj_center(dl);
    lv_obj_add_event_cb(s_degb, deg_cb, LV_EVENT_CLICKED, NULL);
    /* 三页 */
    s_track = kui_obj(root); lv_obj_set_size(s_track, 960, 240); lv_obj_set_pos(s_track, -s_pg * 320, 0);
    lv_obj_add_flag(s_track, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_track, swipe, LV_EVENT_PRESSED, NULL); lv_obj_add_event_cb(s_track, swipe, LV_EVENT_RELEASED, NULL);
    lv_obj_move_to_index(s_track, 1);
    static const char *B[] = {"AC", "⌫", "%", "÷", "7", "8", "9", "×", "4", "5", "6", "−", "1", "2", "3", "+", "±", "0", ".", "="};
    lv_obj_t *g = grid(s_track, 0);
    for (int i = 0; i < 20; i++) {
        kt_t kt = i == 0 ? K_AC : i == 19 ? K_EQ : (i % 4 == 3 || i == 2) ? K_OP : i == 1 ? K_FN : K_NUM;
        mkkey(g, B[i], kt, 73, 30);
    }
    grid_place(g, 4, 73);
    static const char *S[] = {"(", ")", ",", "|x|", "⌫", "AC", "x²", "xʸ", "√", "ⁿ√x", "1/x", "÷", "lg", "ln", "logₐb", "eˣ", "10ˣ", "×",
                              "sin", "cos", "tan", "π", "e", "−", "sin⁻¹", "cos⁻¹", "tan⁻¹", "Ans", "+", "="};
    g = grid(s_track, 320);
    for (int i = 0; i < 30; i++) {
        kt_t kt = !strcmp(S[i], "AC") ? K_AC : !strcmp(S[i], "=") ? K_EQ : (i % 6 == 5 || !strcmp(S[i], "+")) ? K_OP : K_FN;
        mkkey(g, S[i], kt, 47, 30);
    }
    grid_place(g, 6, 47);
    lv_obj_t *qp = kui_obj(s_track); lv_obj_set_pos(qp, 640, 0); lv_obj_set_size(qp, 320, 240);
    lv_obj_add_flag(qp, LV_OBJ_FLAG_EVENT_BUBBLE);
    quad_build(qp);
    dots_draw();
    draw_disp();
}
static void destroy(void) { s_root = s_track = s_el = s_rl = s_dl = s_qres = NULL; }
const kui_page_def_t PAGE_CALC = {"calc", create, destroy, false};
