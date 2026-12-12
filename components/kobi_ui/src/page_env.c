/* r4.2 温湿度（DESIGN-r4.2 §2）：板载 SHTC3，补偿后的当前值、舒适度、24 小时趋势（lv_line 双折线，不用画布 / 图表控件）。
 * 视觉沿用天气页的排版语言（大号数字 + 小字说明），无阴影；深色按主题 token（Kobi 深色白身定稿不影响本页）。
 * 传感器缺失时清楚说明，不画 0 值。 */
#include "kui.h"
#include "kenv.h"
#include "cJSON.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static lv_obj_t *s_root, *s_body;
void env_page_refresh(void);
static lv_point_precise_t *s_pt, *s_ph;   /* 折线点（堆上，页面销毁时释放） */
#define CX 22
#define CY 106
#define CW 276
#define CH 92

static void off_pick(int i, void *ud)
{
    (void)ud;
    static const int D[] = {-5, -1, 1, 5};
    int v = g_ext.env_off10;
    if (i >= 0 && i < 4) v += D[i]; else if (i == 4) v = -15; else return;
    v = LV_CLAMP(-50, v, 20);
    char b[64]; snprintf(b, sizeof b, "{\"env\":{\"offset\":%.1f}}", v / 10.0);
    cJSON *r = NULL; kapi_internal("PATCH", "/api/v1/settings", NULL, b, &r); cJSON_Delete(r);
    env_page_refresh();
}
static void off_cb(lv_event_t *e)
{
    (void)e;
    static const char *const L[] = {"偏移 −0.5°", "偏移 −0.1°", "偏移 +0.1°", "偏移 +0.5°", "恢复默认 −1.5°"};
    kui_menu(160, 120, L, NULL, 5, -1, off_pick, NULL);
}
static void draw_missing(void)
{
    lv_obj_t *ic = kui_icon(s_body, "drop", 26, T.on_surface_var); lv_obj_set_pos(ic, 147, 30);
    lv_obj_t *t = kui_label(s_body, "没有检测到温湿度传感器", F_TITLE_M, T.on_surface); lv_obj_set_width(t, 276); lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_pos(t, 22, 68);
    lv_obj_t *d = kui_label(s_body, "读数恢复后会自动显示", F_BODY_M, T.on_surface_var);
    lv_obj_align(d, LV_ALIGN_TOP_MID, 0, 102);
}
static bool history;
static void switch_view(lv_event_t *e)
{
    history = !history;
    kui_btn_set_text(lv_event_get_target_obj(e), history ? "现在" : "24 小时");
    env_page_refresh();
}
static void reading(const char *text, int cx, lv_color_t color)
{
    lv_obj_t *l = kui_label(s_body, text, &kobi_font_d46, color);
    lv_point_t size; lv_text_get_size(&size, text, &kobi_font_d46, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (size.x > 149)
        lv_obj_set_style_text_font(l, &kobi_font_d38, 0);
    lv_obj_align(l, LV_ALIGN_CENTER, cx - 160, -10);
}
static void draw(void)
{
    if (!s_root) return;
    if (s_body) lv_obj_delete(s_body);
    s_body = kui_obj(s_root); lv_obj_set_pos(s_body, 0, 40); lv_obj_set_size(s_body, 320, 200);
    free(s_pt); free(s_ph); s_pt = s_ph = NULL;
    float t, h;
    if (kenv_state() == KENV_UNKNOWN) { lv_obj_t *l = kui_label(s_body, "正在读取…", F_BODY_M, T.on_surface_var); lv_obj_set_pos(l, 22, 20); return; }
    if (!kenv_now(&t, &h)) { draw_missing(); return; }
    char b[96];
    if (!history) {
        lv_obj_t *tc = kui_label(s_body, g_ext.unit ? "室内温度 °F" : "室内温度 °C", F_BODY_M, T.on_surface_var);
        lv_obj_t *hc = kui_label(s_body, "相对湿度", F_BODY_M, T.on_surface_var);
        lv_obj_align(tc, LV_ALIGN_TOP_MID, -77, 30);
        lv_obj_align(hc, LV_ALIGN_TOP_MID, 77, 30);
        snprintf(b, sizeof b, "%.1f°", kapi_temp_conv(t, g_ext.unit));
        reading(b, 83, T.on_surface);
        snprintf(b, sizeof b, "%.0f%%", h);
        reading(b, 237, T.tertiary);
        char ct[40]; kenv_comfort_text(t, h, ct, sizeof ct);
        snprintf(b, sizeof b, "%s%s", ct, kenv_state() == KENV_WARMING ? " · 补偿还在稳定" : "");
        lv_obj_t *status = kui_label(s_body, b, F_BODY_M, T.primary);
        lv_obj_align(status, LV_ALIGN_TOP_MID, 0, 145);
        return;
    }
    /* 24 小时趋势 */
    kenv_pt_t *p = malloc(sizeof *p * (KENV_SLOTS + 1)); int n = p ? kenv_points(p, KENV_SLOTS + 1, 24) : 0;
    float tmin, tmax, hmin, hmax;
    if (n >= 2 && kenv_day(&tmin, &tmax, &hmin, &hmax)) {
        if (tmax - tmin < 2) { float m = (tmax + tmin) / 2; tmin = m - 1; tmax = m + 1; }
        if (hmax - hmin < 10) { float m = (hmax + hmin) / 2; hmin = m - 5; hmax = m + 5; }
        int64_t t0 = (int64_t)hal_unix_now() - 24 * 3600;
        s_pt = malloc(sizeof *s_pt * n); s_ph = malloc(sizeof *s_ph * n);
        if (s_pt && s_ph) {
            for (int i = 0; i < n; i++) {
                float x = CX + CW * (float)(p[i].ts - t0) / (24 * 3600.f); if (x < CX) x = CX; if (x > CX + CW) x = CX + CW;
                s_pt[i].x = x; s_pt[i].y = CY - 40 + CH - CH * (p[i].t - tmin) / (tmax - tmin);
                s_ph[i].x = x; s_ph[i].y = CY - 40 + CH - CH * (p[i].rh - hmin) / (hmax - hmin);
            }
            lv_obj_t *lh = lv_line_create(s_body); lv_line_set_points(lh, s_ph, n);
            lv_obj_set_style_line_width(lh, 2, 0); lv_obj_set_style_line_color(lh, T.tertiary, 0); lv_obj_set_style_line_opa(lh, 150, 0); lv_obj_set_style_line_rounded(lh, true, 0);
            lv_obj_t *lt = lv_line_create(s_body); lv_line_set_points(lt, s_pt, n);
            lv_obj_set_style_line_width(lt, 3, 0); lv_obj_set_style_line_color(lt, T.primary, 0); lv_obj_set_style_line_rounded(lt, true, 0);
        }
        float a, z, x2, y2; if (kenv_day(&a, &z, &x2, &y2)) snprintf(b, sizeof b, "24 小时 %.1f–%.1f° · %.0f–%.0f%%", kapi_temp_conv(a, g_ext.unit), kapi_temp_conv(z, g_ext.unit), x2, y2);
        lv_obj_t *mm = kui_label(s_body, b, F_BODY_S, T.on_surface); lv_obj_align(mm, LV_ALIGN_TOP_MID, 0, 22);
        lv_obj_t *l0 = kui_label(s_body, "24 小时前", F_BODY_S, T.on_surface_var); lv_obj_set_pos(l0, CX, CY - 40 + CH + 4);
        lv_obj_t *l1 = kui_label(s_body, "现在", F_BODY_S, T.on_surface_var); lv_obj_align(l1, LV_ALIGN_TOP_RIGHT, -22, CY - 40 + CH + 4);
    } else {
        lv_obj_t *l = kui_label(s_body, "趋势要攒满 20 分钟才会出现", F_BODY_S, T.on_surface_var); lv_obj_center(l);
    }
    free(p);
}
void env_page_refresh(void) { if (s_root) draw(); }
static void create(lv_obj_t *root, void *param)
{
    (void)param; s_root = root; s_body = NULL;
    history = false;
    lv_obj_t *right;
    kui_bar(root, "温湿度", &right);
    kui_btn(right, NULL, "24 小时", BTN_TEXT, switch_view, NULL);
    kui_ibtn(right, "tune", 20, IB_PLAIN, off_cb, NULL);
    draw();
}
static void destroy(void) { s_root = NULL; s_body = NULL; free(s_pt); free(s_ph); s_pt = s_ph = NULL; }
const kui_page_def_t PAGE_ENV = {"env", create, destroy, false};
