/* Kobi native gravity maze: local play, existing M3E palette, no extra assets. */
#include "kui.h"
#include "kmaze.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

enum { FIELD_Y = 40, FIELD_H = 179, TICK = 25, CAL_N = 20 };
enum { CAL = 0, TILT = 1 };

static unsigned selected_level;

static struct {
    lv_obj_t *root, *board, *ball, *levels, *overlay, *cal_text, *cal_btn;
    lv_timer_t *timer;
    km_game g;
    km_cal cal;
    km_vec poses[3], sum, lo, hi;
    uint32_t last, sample_at;
    int mode, stage, n, missed, settle, px, py;
    bool sampling, stream, was_visible, menu_open;
} S;

static lv_obj_t *shape(lv_obj_t *p, int x, int y, int w, int h, int radius, lv_color_t c)
{
    lv_obj_t *o = kui_obj(p);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_bg_color(o, c, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

static void visible(lv_obj_t *o, bool on)
{
    if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void stream(bool on)
{
    if (S.stream != on) { S.stream = on; hal_imu_stream_set(on); }
}

static int screen_x(float x) { return (int)(x * KUI_W / KM_COLS + .5f); }
static int screen_y(float y) { return FIELD_Y + (int)((y - 1.f)*FIELD_H/(KM_ROWS-2) + .5f); }

static void ball_draw(void)
{
    int x = screen_x(S.g.x) - 6, y = screen_y(S.g.y) - 6;
    if (x != S.px || y != S.py) { S.px = x; S.py = y; lv_obj_set_pos(S.ball, x, y); }
}

static void draw_board(void)
{
    lv_obj_clean(S.board);
    for (int y = 1; y < KM_ROWS - 1; ++y) {
        for (int x = 0; x < KM_COLS;) {
            if (km_cell(S.g.level, x, y) != '#') { ++x; continue; }
            int end = x + 1;
            while (end < KM_COLS && km_cell(S.g.level, end, y) == '#') ++end;
            shape(S.board, screen_x(x), screen_y(y), screen_x(end)-screen_x(x),
                  screen_y(y+1)-screen_y(y), 0, T.sc_highest);
            x = end;
        }
    }
    shape(S.board, 0, 0, KUI_W, FIELD_Y, 0, T.sc_highest);
    shape(S.board, 0, FIELD_Y+FIELD_H, KUI_W, KUI_H-FIELD_Y-FIELD_H, 0, T.sc_highest);
    int gx = screen_x(S.g.gx), gy = screen_y(S.g.gy);
    lv_obj_t *goal = shape(S.board, gx-7, gy-7, 15, 15, LV_RADIUS_CIRCLE, T.tertiary_c);
    lv_obj_set_style_border_color(goal, T.on_tertiary_c, 0);
    lv_obj_set_style_border_width(goal, 1, 0);
    shape(S.board, gx-2, gy-2, 5, 5, LV_RADIUS_CIRCLE, T.on_tertiary_c);
    S.ball = shape(S.board, 0, 0, 12, 12, LV_RADIUS_CIRCLE, T.primary);
    shape(S.ball, 3, 2, 3, 3, LV_RADIUS_CIRCLE, T.on_primary);
    S.px = S.py = -1;
    ball_draw();
}

static const char *const level_labels[KM_LEVELS] = {"第 1 关", "第 2 关", "第 3 关"};
static void restart(unsigned level)
{
    selected_level = level;
    km_start(&S.g, level);
    draw_board();
    kui_btn_set_text(S.levels, level_labels[S.g.level]);
}

static void level_pick(int index, void *ud)
{
    (void)ud;
    if (index >= 0 && index < KM_LEVELS) restart((unsigned)index);
}
static void level_menu_closed(lv_event_t *e) { (void)e; S.menu_open = false; }

static void level_menu(lv_event_t *e)
{
    (void)e;
    kui_user_activity();
    if (S.sampling || S.menu_open) return;
    const char *icons[KM_LEVELS] = {NULL};
    icons[S.g.level] = "check";
    lv_obj_t *overlay = nav_overlay();
    uint32_t before = lv_obj_get_child_count(overlay);
    kui_menu(188, 43, level_labels, icons, KM_LEVELS, -1, level_pick, NULL);
    if (lv_obj_get_child_count(overlay) > before) {
        S.menu_open = true;
        lv_obj_add_event_cb(lv_obj_get_child(overlay, (int32_t)before), level_menu_closed, LV_EVENT_DELETE, NULL);
    }
}

static const char *const instructions[] = {
    "屏幕朝上，把 Kobi 平放",
    "略抬左边，保持不动",
    "略抬上边，保持不动",
};

static bool load_cal(void)
{
    char s[100], tail; int v[9], flip;
    if (!hal_kv_get_str("maze_cal_v1", s, sizeof s) ||
        sscanf(s,"%d %d %d %d %d %d %d %d %d %d %c",&flip,&v[0],&v[1],&v[2],
               &v[3],&v[4],&v[5],&v[6],&v[7],&v[8],&tail) != 10 ||
        flip != hal_kv_get_i32("flip", 0)) return false;
    for (int i = 0; i < 9; ++i) if (v[i] < -1200 || v[i] > 1200) return false;
    return km_calibrate(&S.cal, (km_vec){v[0]*.001f,v[1]*.001f,v[2]*.001f},
        (km_vec){v[3]*.001f,v[4]*.001f,v[5]*.001f}, (km_vec){v[6]*.001f,v[7]*.001f,v[8]*.001f});
}

static void save_cal(void)
{
    int v[9];
    for (int i = 0; i < 3; ++i) {
        v[i*3] = (int)lroundf(S.poses[i].x*1000.f);
        v[i*3+1] = (int)lroundf(S.poses[i].y*1000.f);
        v[i*3+2] = (int)lroundf(S.poses[i].z*1000.f);
    }
    char s[100];
    snprintf(s, sizeof s, "%d %d %d %d %d %d %d %d %d %d", (int)hal_kv_get_i32("flip", 0),
        v[0],v[1],v[2],v[3],v[4],v[5],v[6],v[7],v[8]);
    hal_kv_set_str("maze_cal_v1", s);
}

static void calibration_prompt(const char *text)
{
    S.sampling = false; S.n = 0;
    lv_label_set_text_fmt(S.cal_text, "%d / 3\n%s", S.stage + 1, text ? text : instructions[S.stage]);
    kui_btn_set_text(S.cal_btn, "记录");
    lv_obj_remove_state(S.cal_btn, LV_STATE_DISABLED);
}

static void set_mode(int mode)
{
    S.mode = mode; S.stage = S.n = S.missed = 0;
    S.sampling = false;
    km_stop(&S.g);
    visible(S.overlay, mode == CAL);
    if (mode == CAL) calibration_prompt(NULL);
}

static void recalibrate(lv_event_t *e)
{
    (void)e; kui_user_activity();
    if (S.g.won) restart(S.g.level);
    set_mode(CAL);
}

static void sample_action(lv_event_t *e)
{
    (void)e;
    if (S.mode != CAL || S.sampling) return;
    kui_user_activity();
    S.sampling = true; S.sample_at = lv_tick_get(); S.n = S.missed = 0; S.sum = (km_vec){0};
    lv_obj_add_state(S.cal_btn, LV_STATE_DISABLED);
    kui_btn_set_text(S.cal_btn, "记录中");
}

static void sample(km_vec v)
{
    if (!km_pose_ok(v)) { calibration_prompt("先稳住机身，再按记录"); return; }
    if (!S.n) S.lo = S.hi = v;
    else {
        S.lo = (km_vec){fminf(S.lo.x,v.x),fminf(S.lo.y,v.y),fminf(S.lo.z,v.z)};
        S.hi = (km_vec){fmaxf(S.hi.x,v.x),fmaxf(S.hi.y,v.y),fmaxf(S.hi.z,v.z)};
    }
    if (S.hi.x-S.lo.x > .10f || S.hi.y-S.lo.y > .10f || S.hi.z-S.lo.z > .10f) {
        calibration_prompt("先稳住机身，再按记录"); return;
    }
    S.sum.x += v.x; S.sum.y += v.y; S.sum.z += v.z;
    if (++S.n < CAL_N) return;
    S.poses[S.stage] = (km_vec){S.sum.x/CAL_N,S.sum.y/CAL_N,S.sum.z/CAL_N};
    if (S.stage == 1) {
        /* Third pose is not taken yet: only check that the second changed enough. */
        km_vec a = S.poses[0], b = S.poses[1];
        float dx = a.x-b.x, dy = a.y-b.y, dz = a.z-b.z;
        if (dx*dx+dy*dy+dz*dz < .045f) { calibration_prompt("左边抬高一点，再按记录"); return; }
    }
    if (++S.stage < 3) { calibration_prompt(NULL); return; }
    if (!km_calibrate(&S.cal, S.poses[0], S.poses[1], S.poses[2])) {
        S.stage = 0; calibration_prompt("方向没分开，请从平放重试"); return;
    }
    save_cal();
    set_mode(TILT);
    S.settle = 1;
    kui_toast("放平后开始");
}

static void tick(lv_timer_t *t)
{
    (void)t;
    uint32_t now = lv_tick_get(), dt = now - S.last;
    S.last = now;
    bool on = !strcmp(nav_top_id(), "maze") && !kui_screen_is_off() && !nav_transition_active() && !S.menu_open;
    stream(on && !S.g.won);
    if (!on) {
        if (S.was_visible) {
            km_stop(&S.g);
            if (S.sampling) calibration_prompt(NULL);
        }
        S.was_visible = false;
        return;
    }
    S.was_visible = true;
    if (S.g.won) return;
    km_vec v;
    bool ok = hal_imu_stream_latest(&v.x, &v.y, &v.z) && km_pose_ok(v);
    if (!ok) {
        km_stop(&S.g);
        if (S.missed < 40 && ++S.missed == 40) {
            if (S.mode == CAL) calibration_prompt("未读到体感，请再试一次");
            else kui_toast("未读到体感，已暂停");
        }
        return;
    }
    S.missed = 0;
    if (S.mode == CAL) {
        if (S.sampling && now-S.sample_at >= 120) sample(v);
        return;
    }
    float x, y;
    km_project(&S.cal, v, &x, &y);
    if (S.settle) {
        if (fabsf(x)+fabsf(y) < .10f && ++S.settle >= 5) S.settle = 0;
        else if (fabsf(x)+fabsf(y) >= .10f) S.settle = 1;
        return;
    }
    if (fabsf(x) + fabsf(y) > .13f) kui_user_activity();
    km_step(&S.g, x, y, dt);
    ball_draw();
    if (S.g.won) {
        stream(false);
        lv_obj_set_style_bg_color(S.ball, T.on_tertiary_c, 0);
        kui_toast("过关了");
        if (!g_set.dnd) hal_beep();
    }
}

static void create(lv_obj_t *root, void *param)
{
    (void)param;
    S.root = root;
    S.mode = load_cal() ? TILT : CAL;
    lv_obj_t *right;
    S.board = shape(root, 0, 0, KUI_W, KUI_H, 0, T.sc_low);
    kui_bar(root, "重力迷宫", &right);
    lv_obj_set_style_pad_right(right, 6, 0);
    S.levels = kui_btn(right, NULL, "", BTN_TONAL, NULL, NULL);
    lv_obj_set_size(S.levels, 88, 32);
    lv_obj_add_event_cb(S.levels, level_menu, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(S.levels, recalibrate, LV_EVENT_LONG_PRESSED, NULL);

    S.overlay = shape(root, 29, 55, 262, 129, 16, T.sc_high);
    lv_obj_add_flag(S.overlay, LV_OBJ_FLAG_CLICKABLE);
    S.cal_text = kui_label(S.overlay, "", &kobi_font_r13, T.on_surface);
    lv_obj_set_width(S.cal_text,244);
    lv_obj_set_style_text_align(S.cal_text, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(S.cal_text, LV_ALIGN_TOP_MID, 0, 20);
    S.cal_btn = kui_btn(S.overlay, NULL, "记录", BTN_PTONAL, sample_action, NULL);
    lv_obj_set_size(S.cal_btn, 96, 36); lv_obj_align(S.cal_btn, LV_ALIGN_BOTTOM_MID, 0, -14);

    restart(selected_level);
    visible(S.overlay, S.mode == CAL);
    if (S.mode == CAL) calibration_prompt(NULL);
    S.last = lv_tick_get();
    S.timer = lv_timer_create(tick, TICK, NULL);
}

static void destroy(void)
{
    stream(false);
    if (S.timer) lv_timer_delete(S.timer);
    memset(&S, 0, sizeof S);
}
const kui_page_def_t PAGE_MAZE = {"maze", create, destroy, false};

#ifdef KOBI_SIM
void maze_sim_state(void)
{
    printf("MAZE live=%d level=%u mode=%d stage=%d sample=%d x=%.3f y=%.3f won=%d stream=%d\n",
        S.root != NULL, S.g.level, S.mode, S.stage, S.sampling, S.g.x, S.g.y, S.g.won, S.stream);
}
#endif
