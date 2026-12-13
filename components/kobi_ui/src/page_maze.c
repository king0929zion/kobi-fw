/* Kobi native gravity maze: local play, existing M3E palette, no extra assets. */
#include "kui.h"
#include "kmaze.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Preserve the top navigation strip; use the rest of the LCD as the field. */
enum { FIELD_Y = 40, FIELD_END = KUI_H - 5, FIELD_H = FIELD_END - FIELD_Y, TICK = 25, CAL_N = 20 };
enum { LEVEL_COLS = 3, LEVEL_PER_PAGE = 6, LEVEL_PAGES = (KM_LEVELS + LEVEL_PER_PAGE - 1) / LEVEL_PER_PAGE };
enum { CAL = 0, TILT = 1 };

static unsigned selected_level;

static struct {
    lv_obj_t *root, *board, *ball, *paint, *levels, *overlay, *cal_text, *cal_btn;
    lv_obj_t *menu, *menu_grid, *menu_status, *menu_prev, *menu_next;
    unsigned menu_page;
    lv_timer_t *timer;
    km_game g;
    km_cal cal;
    km_vec poses[3], sum, lo, hi, paint_dir;
    uint32_t last, sample_at, flash_at, loss_at, cal_seq;
    int mode, stage, n, settle, px, py;
    hal_imu_state_t imu_state, warning_state;
    bool sampling, stream, was_visible, flash, loss, warning, reconnecting, cal_seq_valid;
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

/* A painted dot rotates with actual ball displacement (no fake time-based
 * motion). There is only one extra small LVGL object and no redraw of the maze. */
static void roll_paint(float dx, float dy)
{
    float length2 = dx*dx + dy*dy;
    if (length2 < .000002f) return;
    float length = sqrtf(length2), ux=-dy/length, uy=dx/length;
    float angle=length/KM_BALL_R, sn=sinf(angle), cs=cosf(angle);
    km_vec p=S.paint_dir;
    float along=(ux*p.x+uy*p.y)*(1.f-cs);
    S.paint_dir=(km_vec){p.x*cs+uy*p.z*sn+ux*along,
                         p.y*cs-ux*p.z*sn+uy*along,
                         p.z*cs+(ux*p.y-uy*p.x)*sn};
    visible(S.paint,S.paint_dir.z > .06f);
    if (S.paint_dir.z > .06f) {
        int x=5+(int)lroundf(4.2f*S.paint_dir.x);
        int y=5+(int)lroundf(4.2f*S.paint_dir.y);
        lv_obj_set_pos(S.paint,x,y);
    }
}
static void impact_feedback(uint32_t now)
{
    if (S.g.impact > 2.8f) {
        S.flash_at=now;
        if (!S.flash) lv_obj_set_style_bg_color(S.ball,lv_color_mix(T.on_primary,T.primary,58),0);
        S.flash=true;
    } else if (S.flash && now-S.flash_at >= 85) {
        S.flash=false;
        lv_obj_set_style_bg_color(S.ball,T.primary,0);
    }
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
    S.paint=shape(S.ball,3,2,3,3,LV_RADIUS_CIRCLE,T.on_primary);
    S.paint_dir=(km_vec){-.46f,-.55f,.697f};
    S.flash=false;
    S.px = S.py = -1;
    ball_draw();
}

static void level_text(char *buf, size_t size, unsigned level)
{
    snprintf(buf, size, "第 %u 关", level + 1);
}

static void restart(unsigned level)
{
    km_start(&S.g, level);
    selected_level = S.g.level;
    draw_board();
    char text[20]; level_text(text, sizeof text, S.g.level);
    kui_btn_set_text(S.levels, text);
}

static void level_close(lv_event_t *e)
{
    if (lv_event_get_current_target(e) == lv_event_get_target(e) && S.menu)
        lv_obj_delete_async(S.menu);
}

static void level_menu_closed(lv_event_t *e)
{
    if (lv_event_get_target(e) == S.menu)
        S.menu = S.menu_grid = S.menu_prev = S.menu_next = S.menu_status = NULL;
}

static void level_pick(lv_event_t *e)
{
    unsigned level = (unsigned)(uintptr_t)lv_event_get_user_data(e);
    if (!S.menu || level >= KM_LEVELS) return;
    kui_user_activity();
    restart(level);
    /* A held tilt while making a selection must not launch the new ball. */
    if (S.mode == TILT) S.settle = 1;
    lv_obj_delete_async(S.menu);
}

static void level_page_draw(void)
{
    lv_obj_clean(S.menu_grid);
    for (unsigned i = 0; i < LEVEL_PER_PAGE; ++i) {
        unsigned level = S.menu_page * LEVEL_PER_PAGE + i;
        if (level >= KM_LEVELS) break;
        bool current = level == S.g.level;
        char text[20]; level_text(text, sizeof text, level);
        lv_obj_t *b = kui_btn(S.menu_grid, current ? "check" : NULL, text,
                             current ? BTN_FILLED : BTN_TONAL, level_pick, (void *)(uintptr_t)level);
        lv_obj_set_style_pad_hor(b, 3, 0); /* Leave room for the check on 320 px displays. */
        lv_obj_set_pos(b, (int)(i % LEVEL_COLS)*86, (int)(i / LEVEL_COLS)*54);
        lv_obj_set_size(b, 80, 46);
    }
    lv_label_set_text_fmt(S.menu_status, "%u / %u", S.menu_page + 1, (unsigned)LEVEL_PAGES);
    if (!S.menu_page) lv_obj_add_state(S.menu_prev, LV_STATE_DISABLED);
    else lv_obj_remove_state(S.menu_prev, LV_STATE_DISABLED);
    if (S.menu_page + 1 >= LEVEL_PAGES) lv_obj_add_state(S.menu_next, LV_STATE_DISABLED);
    else lv_obj_remove_state(S.menu_next, LV_STATE_DISABLED);
}

static void level_page(lv_event_t *e)
{
    bool next = lv_event_get_user_data(e) != NULL;
    if (!S.menu || (next ? S.menu_page + 1 >= LEVEL_PAGES : !S.menu_page)) return;
    kui_user_activity();
    if (next) ++S.menu_page; else --S.menu_page;
    level_page_draw();
}

static void level_menu(lv_event_t *e)
{
    (void)e;
    kui_user_activity();
    if (S.sampling || S.menu || !S.root) return;
    km_stop(&S.g);
    stream(false);
    S.menu_page = S.g.level / LEVEL_PER_PAGE;

    S.menu = kui_obj(nav_overlay());
    lv_obj_set_size(S.menu, KUI_W, KUI_H);
    lv_obj_set_style_bg_color(S.menu, T.dark ? lv_color_black() : lv_color_hex(0x120c1e), 0);
    lv_obj_set_style_bg_opa(S.menu, T.dark ? 140 : 97, 0);
    lv_obj_add_flag(S.menu, LV_OBJ_FLAG_CLICKABLE | KUI_FLAG_MODAL);
    lv_obj_add_event_cb(S.menu, level_close, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(S.menu, level_menu_closed, LV_EVENT_DELETE, NULL);

    lv_obj_t *panel = shape(S.menu, 20, 18, 280, 204, 22, T.sc_high);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *title = kui_label(panel, "选择关卡", &kobi_font_b14, T.on_surface);
    lv_obj_set_pos(title, 14, 13);
    lv_obj_t *current = kui_label(panel, "", &kobi_font_r12, T.on_surface_var);
    lv_label_set_text_fmt(current, "当前第 %u 关", S.g.level + 1);
    lv_obj_align(current, LV_ALIGN_TOP_RIGHT, -15, 15);

    S.menu_grid = kui_obj(panel);
    lv_obj_set_pos(S.menu_grid, 14, 44);
    lv_obj_set_size(S.menu_grid, 252, 100);

    S.menu_prev = kui_btn(panel, "back", "上页", BTN_TEXT, level_page, NULL);
    S.menu_next = kui_btn(panel, NULL, "下页", BTN_TEXT, level_page, (void *)(uintptr_t)1);
    lv_obj_set_pos(S.menu_prev, 14, 156);
    lv_obj_set_pos(S.menu_next, 186, 156);
    lv_obj_set_size(S.menu_prev, 80, 40);
    lv_obj_set_size(S.menu_next, 80, 40);
    lv_obj_set_style_opa(S.menu_prev, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_set_style_opa(S.menu_next, LV_OPA_40, LV_STATE_DISABLED);
    S.menu_status = kui_label(panel, "", &kobi_font_r13, T.on_surface_var);
    lv_obj_align(S.menu_status, LV_ALIGN_BOTTOM_MID, 0, -20);
    level_page_draw();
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
    S.mode = mode; S.stage = S.n = 0;
    S.sampling = S.warning = S.loss = S.reconnecting = false;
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
    if (S.warning) {
        kui_user_activity();
        stream(false);
        stream(true);
        S.loss = false;
        lv_label_set_text(S.cal_text, "正在重新连接体感…");
        lv_obj_add_state(S.cal_btn, LV_STATE_DISABLED);
        /* The next failure can update this view even if the status is unchanged. */
        S.reconnecting = true;
        return;
    }
    if (S.mode != CAL || S.sampling) return;
    kui_user_activity();
    S.sampling = true; S.sample_at = lv_tick_get(); S.n = 0;
    S.cal_seq_valid = false; S.sum = (km_vec){0};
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

static void imu_warning(hal_imu_state_t state)
{
    if (S.warning && S.warning_state == state && !S.reconnecting) return;
    S.reconnecting = false;
    S.warning = true; S.warning_state = state;
    S.sampling = false; S.n = 0;
    const char *msg;
    switch (state) {
    case HAL_IMU_MISSING: msg = "未检测到板载体感"; break;
    case HAL_IMU_DISABLED: msg = "安全模式已停用体感"; break;
    case HAL_IMU_RESOURCE: msg = "暂时无法启动体感"; break;
    default: msg = "体感连接中断，正在重试"; break;
    }
    lv_label_set_text(S.cal_text, msg);
    kui_btn_set_text(S.cal_btn, state == HAL_IMU_DISABLED ? "未启用" : "重试");
    if (state == HAL_IMU_DISABLED) lv_obj_add_state(S.cal_btn, LV_STATE_DISABLED);
    else lv_obj_remove_state(S.cal_btn, LV_STATE_DISABLED);
    visible(S.overlay, true);
}

static void tick(lv_timer_t *t)
{
    (void)t;
    uint32_t now = lv_tick_get(), dt = now - S.last;
    S.last = now;
    bool on = !strcmp(nav_top_id(), "maze") && !kui_screen_is_off() && !nav_transition_active() && !S.menu;
    stream(on && !S.g.won);
    if (!on) {
        if (S.was_visible) {
            km_stop(&S.g);
            if (S.sampling) calibration_prompt(NULL);
        }
        S.was_visible = false;
        S.loss = false;
        return;
    }
    S.was_visible = true;
    if (S.g.won) return;
    km_vec v;
    uint32_t seq;
    S.imu_state = hal_imu_stream_latest(&v.x, &v.y, &v.z, &seq);
    if (S.imu_state != HAL_IMU_READY) {
        km_stop(&S.g);
        impact_feedback(now);
        if (!S.loss) { S.loss = true; S.loss_at = now; }
        unsigned wait = S.imu_state == HAL_IMU_MISSING || S.imu_state == HAL_IMU_DISABLED
                     || S.imu_state == HAL_IMU_RESOURCE ? 275 : 1000;
        if (now - S.loss_at >= wait) imu_warning(S.imu_state);
        return;
    }
    S.loss = false;
    if (S.warning) {
        S.warning = S.reconnecting = false;
        if (S.mode == CAL) calibration_prompt(NULL);
        else { visible(S.overlay, false); S.settle = 1; kui_toast("体感已恢复，放平继续"); }
    }
    if (!km_pose_ok(v)) {
        /* The IMU did answer. Dynamic acceleration is not a sensor failure. */
        km_stop(&S.g);
        impact_feedback(now);
        if (S.mode == CAL && S.sampling && now-S.sample_at >= 120)
            calibration_prompt("先稳住机身，再按记录");
        return;
    }
    if (S.mode == CAL) {
        if (S.sampling && now-S.sample_at >= 1700) {
            calibration_prompt("记录未完成，再试一次");
            return;
        }
        if (S.sampling && now-S.sample_at >= 120 && (!S.cal_seq_valid || seq != S.cal_seq)) {
            S.cal_seq = seq; S.cal_seq_valid = true;
            sample(v);
        }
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
    float before_x=S.g.x, before_y=S.g.y;
    km_step(&S.g, x, y, dt);
    ball_draw();
    roll_paint(S.g.x-before_x,S.g.y-before_y);
    impact_feedback(now);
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
    if (S.menu) lv_obj_delete(S.menu);
    if (S.timer) lv_timer_delete(S.timer);
    memset(&S, 0, sizeof S);
}
const kui_page_def_t PAGE_MAZE = {"maze", create, destroy, false};

#ifdef KOBI_SIM
void maze_sim_state(void)
{
    printf("MAZE live=%d level=%u mode=%d stage=%d sample=%d x=%.3f y=%.3f won=%d stream=%d selectorPage=%u vx=%.3f vy=%.3f impact=%.3f paintX=%d paintY=%d paint=%d flash=%d imu=%d warning=%d warningState=%d n=%d\n",
        S.root != NULL, S.g.level, S.mode, S.stage, S.sampling, S.g.x, S.g.y, S.g.won, S.stream,
        S.menu ? S.menu_page + 1 : 0, S.g.vx, S.g.vy, S.g.impact,
        S.paint ? (int)lv_obj_get_x(S.paint) : 0, S.paint ? (int)lv_obj_get_y(S.paint) : 0,
        S.paint && !lv_obj_has_flag(S.paint,LV_OBJ_FLAG_HIDDEN), S.flash,
        S.imu_state, S.warning, S.warning_state, S.n);
}
#endif
