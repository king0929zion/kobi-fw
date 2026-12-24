/* 桌面：Kobi 触摸互动 + 行为调度 + 三方向手势（原型 pages-main.js desktop + kobi.js DeskKobi） */
#include "kui.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define TAU 6.28318530717958647692f
static const float DESK_X = 160, DESK_Y = 118, AI_X = 58, AI_Y = 112;
#define AI_S (.62f * 150.f / 136.f)

typedef struct { float freq, spring, amp, hidden; } persona_t;
static const persona_t PERSONA[4] = {{.8f, .7f, .75f, .06f}, {1.3f, 1.25f, 1.12f, .08f}, {.62f, .85f, .8f, .05f}, {1.1f, 1.1f, 1.05f, .13f}};
static const persona_t *P(void) { int i = g_set.personality; return &PERSONA[i < 0 || i > 3 ? 1 : i]; }

static lv_obj_t *s_root, *s_deco;
static lv_timer_t *s_sched;
static bool s_enabled;
bool desk_touch_down(void);

/* ---------- 行为调度状态 ---------- */
typedef struct { const char *id; float min, max, w; bool major; } act_t;
static const act_t ACTS[] = {
    {"look", 8, 18, 3, false}, {"doubleBlink", 6, 14, 1.4f, false}, {"tilt", 20, 45, 1.2f, true},
    {"wander", 25, 60, 1.6f, true}, {"stretch", 40, 90, .9f, true}, {"sleepy", 60, 120, .35f, true}, {"curious", 30, 70, .7f, true},
};
#define NACT (int)(sizeof ACTS / sizeof ACTS[0])
/* Called every 50 ms even with autonomous actions off. Preserve fractional seconds across wrap. */
static double desk_time(void)
{
    static uint32_t last;
    static uint64_t elapsed;
    uint32_t now=lv_tick_get();
    elapsed+=(uint32_t)(now-last); last=now;
    return (double)elapsed/1000.;
}
static double s_last[NACT];
static bool s_last_set[NACT];
static int s_recent[5], s_nrecent;
static double s_last_touch = -1e9f, s_last_hidden = -1e9f, s_last_major = -1e9f, s_check_at;
static double s_taps[8]; static int s_ntaps;
static float s_last_dir;
static bool s_pressing;
/* 进行中的动作（可被打断） */
typedef struct { double at; int what; float a, b; } step_t;
static step_t s_steps[8]; static int s_nsteps; static double s_busy_until;
static bool s_wander_active;

static void interrupt(void)
{
    kobi_phys_t p = kobi_phys(KOBI);
    if (s_nsteps || s_busy_until > desk_time()) {
        s_nsteps = 0; s_busy_until = 0;
        if (s_wander_active) { p.ox->t = 0; p.oy->t = 0; p.ox->k = p.oy->k = 120; p.ox->z = p.oy->z = .95f; s_wander_active = false; }
        p.sx->t = 1; p.sy->t = 1; *p.breath_rate = 1;
    }
    p.rot->t = 0;
}
static void plan(float delay_s, int what, float a, float b)
{
    if (s_nsteps < 8) s_steps[s_nsteps++] = (step_t){desk_time() + delay_s, what, a, b};
}

/* ---------- 轻点：按部位产生不同局部形变 ---------- */
static void tap(float px, float py)
{
    kobi_t *k = KOBI;
    double t = desk_time();
    interrupt();
    s_last_touch = t;
    int n = 0;
    for (int i = 0; i < s_ntaps; i++) if (t - s_taps[i] < 1.4f) s_taps[n++] = s_taps[i];
    s_ntaps = n;
    if (s_ntaps < 8) s_taps[s_ntaps++] = t;
    float cx, cy; kobi_get_center(k, &cx, &cy);
    float s = kobi_unit_scale(k), lx = (px - cx) / s, ly = (py - cy) / s, ang = atan2f(ly, lx), a = P()->amp;
    kobi_look(k, LV_CLAMP(-1.f, lx / 90.f, 1.f), LV_CLAMP(-1.f, ly / 90.f, 1.f), 900, .2f);
    kobi_phys_t p = kobi_phys(k);
    if (kobi_near_eye(k, lx, ly, 26)) { kobi_blink(k); kobi_dent(k, ang, .07f); }
    else if (ly < -45 && fabsf(lx) < 60) { kobi_dent(k, -TAU / 4, .17f * a); p.sy->v += -2.2f * a; p.sx->v += 1.2f * a; }   /* 顶部下压 */
    else if (ly > 45) { kobi_dent(k, TAU / 4, .12f * a); p.sx->v += 1.8f * a; p.sy->v += -1.1f * a; }                       /* 底部挤压 */
    else { float side = lx < 0 ? -1.f : 1.f; kobi_dent(k, ang, .15f * a); p.ox->v += -side * 70 * a; p.rot->v += -side * 40 * a; }  /* 左右侧偏移 */
    if (s_ntaps >= 5 && kui_rnd(0, 1) < .45f && t - s_last_hidden > 6) { s_last_hidden = t; kobi_emote(k, "surprised", 1200); return; }
    if (s_ntaps >= 3) { kobi_expr(k, "happy", 1100); p.rot->v += (kui_rnd(0, 1) < .5f ? -1 : 1) * 60 * a; return; }
    /* 低概率隐藏动作 */
    if (t - s_last_hidden < 18) return;
    float pr = P()->hidden; if (s_ntaps >= 2) pr *= 1.6f;
    if (kui_rnd(0, 1) > pr) return;
    s_last_hidden = t;
    static int previous=-1;
    int pick=rand()%3;
    if (pick==previous) pick=(pick+1+rand()%2)%3;
    previous=pick;
    if (pick == 0) { plan(.28f, 10, 0, 0); }               /* 偷偷开心 */
    else if (pick == 1) { plan(.28f, 11, lx, ly); }        /* 疑惑歪头 */
    else { plan(.28f, 12, kui_rnd(0, 1) < .5f ? -1 : 1, 0); }   /* 果冻摇摇 */
}

static void press_start(void)
{
    kobi_t *k = KOBI; kobi_phys_t p = kobi_phys(k);
    interrupt(); s_pressing = true; s_last_touch = desk_time();
    p.sy->t = .9f; p.sx->t = 1.05f;
    kobi_press_expr(k, true);
}
static void press_end(void)
{
    if (!s_pressing) return;
    kobi_t *k = KOBI; kobi_phys_t p = kobi_phys(k);
    s_pressing = false;
    p.sy->t = 1; p.sx->t = 1; p.sy->v += 1.6f;
    kobi_press_expr(k, false);
    double t = desk_time();
    if (t - s_last_hidden > 18 && kui_rnd(0, 1) < P()->hidden * 1.4f) { s_last_hidden = t; kobi_expr(k, "sleepy", 1500); plan(1.3f, 20, 0, 0); }   /* 懒懒眯眼 */
}

/* ---------- 动作 ---------- */
static void do_action(int id)
{
    kobi_t *k = KOBI; kobi_phys_t p = kobi_phys(k); float A = P()->amp;
    const char *nm = ACTS[id].id;
    if (!strcmp(nm, "look")) { float a = kui_rnd(0, TAU); kobi_look(k, cosf(a) * .8f, sinf(a) * .5f, (int)kui_rnd(500, 2000), .45f); }
    else if (!strcmp(nm, "doubleBlink")) { kobi_blink(k); plan(.26f, 30, 0, 0); }
    else if (!strcmp(nm, "tilt")) { float s = kui_rnd(0, 1) < .5f ? -1.f : 1.f; kobi_look(k, s * .4f, -.1f, 1400, .32f); plan(.3f, 31, s * 6 * A, 0); plan(1.9f, 32, 0, 0); s_busy_until = desk_time() + 1.9f; }
    else if (!strcmp(nm, "stretch")) { p.sy->t = 1.07f; p.sx->t = .95f; kobi_expr(k, "happy", 900); plan(.8f, 33, 0, 0); s_busy_until = desk_time() + .8f; }
    else if (!strcmp(nm, "sleepy")) { kobi_expr(k, "sleepy", 2600); *p.breath_rate = .6f; plan(2.7f, 34, 0, 0); s_busy_until = desk_time() + 2.7f; }
    else if (!strcmp(nm, "curious")) { kobi_emote(k, "curious", 1700); s_busy_until = desk_time() + 1.8f; }
    else if (!strcmp(nm, "wander")) {
        /* 小范围游动：先看目标 → 轻微倾斜 → 柔软挪动 → 停留观察 → 回中央；越靠边越少继续外移 */
        float bx = 0, by = 0, ba = 0; bool found = false;
        for (int i = 0; i < 6; i++) {
            float ang = kui_rnd(0, TAU);
            if (fabsf(sinf((ang - s_last_dir) / 2)) < .3f && i < 4) continue;
            float rx = kui_rnd(12, 22) * cosf(ang) * A, ry = kui_rnd(7, 14) * sinf(ang) * A;
            float edge = (rx / 22) * (rx / 22) + (ry / 14) * (ry / 14);
            if (kui_rnd(0, 1) < 1 - edge * .5f) { bx = rx; by = ry; ba = ang; found = true; break; }
            if (!found && bx == 0 && by == 0) { bx = rx * .6f; by = ry * .6f; ba = ang; }
        }
        s_last_dir = ba;
        float sg = bx < 0 ? -1.f : 1.f;
        kobi_look(k, sg * .9f, by / 14 * .7f, 1600, .4f);
        float stay = kui_rnd(1.8f, 4.2f);
        s_wander_active = true;
        plan(.35f, 40, sg * 4, 0);
        float pause=kui_rnd(.54f,.94f);
        if (pause>.81f) plan(.49f,30,0,0);
        plan(pause,41,bx,by);
        plan(2.1f, 42, 0, 0);
        plan(2.1f + stay, 43, sg, 0);
        plan(2.1f + stay + 2.6f, 44, 0, 0);
        s_busy_until = desk_time() + 2.1f + stay + 2.6f;
    }
}
static void run_step(step_t *st)
{
    kobi_t *k = KOBI; kobi_phys_t p = kobi_phys(k);
    switch (st->what) {
    case 10: kobi_expr(k, "happy", 1300); plan(.2f, 13, 0, 0); break;
    case 13: p.rot->v += 70; break;
    case 11: kobi_look(k, st->a > 0 ? .6f : -.6f, st->b / 120, 1400, .32f); plan(.42f, 14, st->a, 0); break;
    case 14: kobi_expr(k, "puzzled", 1400); p.rot->t = st->a > 0 ? 6 : -6; plan(1.3f, 32, 0, 0); break;
    case 12: p.rot->t = st->a * 9; plan(.3f, 15, st->a, 0); break;
    case 15: p.rot->t = 0; p.rot->v += -st->a * 90; break;
    case 20: p.sy->v += 2.4f; p.sx->v += -1; break;
    case 30: kobi_blink(k); break;
    case 31: p.rot->t = st->a; break;
    case 32: p.rot->t = 0; break;
    case 33: p.sy->t = 1; p.sx->t = 1; break;
    case 34: *p.breath_rate = 1; kobi_blink(k); break;
    case 40: p.rot->t = st->a; break;
    case 41: p.ox->k = p.oy->k = 38 * P()->spring; p.ox->z = p.oy->z = 1; p.ox->t = st->a; p.oy->t = st->b; p.sy->v += -.4f; break;
    case 42: p.rot->t = 0; if (kui_rnd(0, 1) < .5f) kobi_look(k, kui_rnd(-1, 1), kui_rnd(-.5f, .5f), 900, .5f); break;
    case 43: if (kui_rnd(0, 1) < .25f) kobi_look(k, -st->a * .7f, 0, 800, .32f); p.ox->t = 0; p.oy->t = 0; p.rot->t = -st->a * 2; break;
    case 44: p.rot->t = 0; p.ox->k = p.oy->k = 120; p.ox->z = p.oy->z = .95f; s_wander_active = false; break;
    }
}

static void sched_cb(lv_timer_t *tm)
{
    (void)tm;
    double t = desk_time();
    /* 执行到期的步骤 */
    for (int i = 0; i < s_nsteps;) {
        if (t >= s_steps[i].at) {
            step_t st=s_steps[i]; --s_nsteps;
            memmove(s_steps+i,s_steps+i+1,(size_t)(s_nsteps-i)*sizeof *s_steps);
            run_step(&st);
        }
        else i++;
    }
    if (!s_enabled || !KOBI || s_pressing || kui_screen_is_off() || desk_touch_down()) return;
    { extern int kapi_idle_life(void); if (!kapi_idle_life()) return; }   /* r4.0：关闭待机小动作 */
    if (t < s_check_at) return;
    s_check_at = t + kui_rnd(1, 2.6f);
    if (s_busy_until > t || s_nsteps) return;
    if (t - s_last_touch < 4) return;
    float f = P()->freq, cool = kui_rnd(10, 20) / f;
    int ids[NACT]; float ws[NACT]; int nc = 0; float tot = 0;
    for (int i = 0; i < NACT; i++) {
        const act_t *a = &ACTS[i];
        double last = s_last_set[i] ? s_last[i] : -a->min / 2;
        float since = t - last;
        if (since < a->min / f) continue;
        if (a->major && t - s_last_major < cool) continue;
        float w = a->w * fminf(1, (since - a->min / f) / ((a->max - a->min) / f) + .25f);
        for (int r = (s_nrecent > 2 ? s_nrecent - 2 : 0); r < s_nrecent; r++) if (s_recent[r] == i) { w *= .35f; break; }
        if (i == 2 && g_set.personality == 3) w *= 1.6f;
        ids[nc] = i; ws[nc] = w; nc++; tot += w;
    }
    if (!nc) return;
    if (kui_rnd(0, 1) > fminf(.85f, tot / 5)) return;
    float r = kui_rnd(0, tot); int pick = ids[0];
    for (int i = 0; i < nc; i++) { r -= ws[i]; if (r <= 0) { pick = ids[i]; break; } }
    s_last[pick] = t; s_last_set[pick] = true;
    if (s_nrecent == 5) { memmove(s_recent, s_recent + 1, 4 * sizeof(int)); s_nrecent = 4; }
    s_recent[s_nrecent++] = pick;
    if (ACTS[pick].major) s_last_major = t;
    do_action(pick);
}

void desk_kobi_set_enabled(bool on)
{
    s_enabled = on;
    if (!on && KOBI) interrupt();
}

/* ---------- 桌面跟手过渡（Desk.apply 的 Kobi 与点缀部分） ---------- */
static lv_obj_t *ai_right_obj(void);
void desk_apply(const char *t, float p)
{
    if (!KOBI) return;
    if (!strcmp(t, "ai")) {
        lv_opa_t o = (lv_opa_t)(LV_CLAMP(0.f,1-p*2.f,1.f)*255);
        /* Only the four corners change. The parent spans the whole display. */
        if (s_deco) for (uint32_t i=0;i<lv_obj_get_child_count(s_deco);i++) {
            lv_obj_t *child = lv_obj_get_child(s_deco,i);
            if (lv_obj_get_style_opa(child,0)!=o) lv_obj_set_style_opa(child,o,0);
        }
        kobi_set_pos(KOBI, DESK_X + (AI_X - DESK_X) * p, DESK_Y + (AI_Y - DESK_Y) * p, 1 + (AI_S - 1) * p);
        (void)ai_right_obj;
        extern void ai_apply_progress(float p);
        ai_apply_progress(p);
    } else if (!strcmp(t, "apps")) kobi_set_pos(KOBI, DESK_X + p * 320, DESK_Y, 1);
    else if (!strcmp(t, "control")) kobi_set_pos(KOBI, DESK_X, DESK_Y - p * 240, 1);
}
static lv_obj_t *ai_right_obj(void) { return NULL; }

/* ---------- 第 5 节：拖动 Kobi 时预显目标（上 控制中心 / 右 应用 / 左 AI），越过阈值松手才进入；IMU 拿起 / 放平 / 倒置 ---------- */
static lv_obj_t *s_pv; static const char *s_pv_tgt;
static void pv_hide(void) { if (s_pv) { lv_obj_delete(s_pv); s_pv = NULL; } s_pv_tgt = NULL; }
static void pv_show(const char *tgt, float k)
{
    if (!s_root) return;
    if (!s_pv || s_pv_tgt != tgt) {
        pv_hide(); s_pv_tgt = tgt;
        bool ctl = !strcmp(tgt, "control"), ai = !strcmp(tgt, "ai");
        s_pv = kui_obj(s_root); lv_obj_set_size(s_pv, LV_SIZE_CONTENT, 30);
        lv_obj_set_style_radius(s_pv, 15, 0); lv_obj_set_style_bg_color(s_pv, T.primary_c, 0); lv_obj_set_style_bg_opa(s_pv, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_hor(s_pv, 12, 0); lv_obj_set_flex_flow(s_pv, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(s_pv, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER); lv_obj_set_style_pad_column(s_pv, 6, 0);
        kui_icon(s_pv, ctl ? "tune" : ai ? "chat" : "apps", 16, T.on_primary_c);
        kui_label(s_pv, ctl ? "控制中心" : ai ? "AI 对话" : "应用", &kobi_font_b12, T.on_primary_c);
        lv_obj_align(s_pv, ctl ? LV_ALIGN_TOP_MID : ai ? LV_ALIGN_LEFT_MID : LV_ALIGN_RIGHT_MID, 0, ctl ? 10 : 0);
        if (!ctl) lv_obj_set_x(s_pv, ai ? 10 : -10);
    }
    float f=LV_CLAMP(0.f,k,1.f);
    lv_obj_set_style_opa(s_pv,(lv_opa_t)(f*f*(3-2*f)*255),0);
    lv_obj_set_style_bg_color(s_pv,lv_color_mix(T.primary,T.primary_c,(uint8_t)(255*LV_CLAMP(0.f,(f-.7f)/.3f,1.f))),0);
}
/* A diagonal or reversing swipe must not inherit an earlier fling. */
static float drag_speed(const char *t,float vx,float vy)
{
    return !t?0:!strcmp(t,"control")?-vy:!strcmp(t,"ai")?-vx:vx;
}
static float drag_gate(const char *t,float dx,float dy,float speed)
{
    float main=t && !strcmp(t,"control")?-dy:fabsf(dx);
    float other=t && !strcmp(t,"control")?fabsf(dx):fabsf(dy);
    if (other>.72f*main) return 54.f;
    return 54.f-16.f*LV_CLAMP(0.f,(speed-.35f)/.65f,1.f);
}
/* Re-evaluate on every point, including lift. The 7px diagonal band keeps
 * the pill stable until the finger clearly commits to the new axis. */
static const char *drag_target(float x,float y,const char *prev)
{
    float side=fabsf(x), up=-y;
    if (fmaxf(side,up)<10 || y>side+7) return NULL;
    if (prev && fabsf(up-side)<7) {
        if (!strcmp(prev,"control") && up>=10) return prev;
        if (side>=10 && !strcmp(prev,x<0?"ai":"apps")) return prev;
    }
    if (up>side) return "control";
    return x<0?"ai":"apps";
}
static imu_det_t s_imu; static lv_timer_t *s_imu_t; static bool s_imu_ok = true;
static void imu_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_root || !KOBI || kui_screen_is_off() || !s_imu_ok) return;
    float ax, ay, az;
    if (!hal_imu_read(&ax, &ay, &az)) { s_imu_ok = false; return; }   /* 没有 IMU：停止轮询 */
    int ev = imu_det_feed(&s_imu, ax, ay, az, 100);
    if (ev == 1) { kobi_look(KOBI, 0, -.9f, 1500, .5f); kobi_expr(KOBI, "surprised", 900); }               /* 拿起：抬眼 */
    else if (ev == 2) { kobi_phys_t p = kobi_phys(KOBI); p.sy->v += 1.4f; p.sx->v -= .7f; kobi_look_off(KOBI, .6f); }   /* 放平：回弹 */
    else if (ev == 3) kui_toast("屏幕倒过来了？长按 BOOT 2 秒可以翻转显示");                              /* 持续倒置才建议 */
}

/* ---------- 触摸处理 ---------- */
static float rubber(float v, float lo, float hi)
{
    float edge = LV_CLAMP(lo, v, hi);
    float d = v - edge;
    return edge + d * 12.f / (36.f + fabsf(d));
}
typedef struct { float origin_x, origin_y; bool down, on_kobi, on_bub, moved, lp, dragging, sheet; lv_point_t start, last; uint32_t t0, tl; float vx, vy; const char *tgt; float p0; } touch_t;
static touch_t TS;
/* r4.2 桌面气泡（bubble.c）：按在气泡里的手势归气泡，其余不变 */
extern bool bubble_hit(lv_point_t p); extern void bubble_press(lv_point_t p); extern void bubble_drag(lv_point_t p);
extern void bubble_release(lv_point_t p); extern void bubble_cancel(void); extern void bubble_ui_nav(void);
extern void bubble_ui_attach(lv_obj_t *root); extern void bubble_ui_detach(void);
bool desk_touch_down(void) { return TS.down; }
static int s_cancels;   /* r4.1：取消次数（模拟器测试读取） */
#if defined(KOBI_SIM)
int desk_debug_state(char *out, size_t cap)   /* {"down","pv","navActive","cancels","ox","oy","sx","sy"} */
{
    kobi_phys_t p = kobi_phys(KOBI);
    return snprintf(out, cap, "{\"down\":%s,\"pv\":%s,\"navActive\":%s,\"cancels\":%d,\"oxT\":%.2f,\"oyT\":%.2f,\"sx\":%.2f,\"sy\":%.2f,\"rot\":%.2f}",
                    TS.down ? "true" : "false", s_pv ? "true" : "false", nav_desk_active() ? "true" : "false", s_cancels, p.ox->t, p.oy->t, *p.stretch_x, *p.stretch_y, *p.extra_rot);
}
#endif
static void touch_ev(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    lv_indev_t *in = lv_indev_active();
    if (!in && c != LV_EVENT_INDEV_RESET) return;
    lv_point_t pt = TS.last; if (in) lv_indev_get_point(in, &pt);
    uint32_t now = lv_tick_get();
    kui_user_activity();
    if (c == LV_EVENT_PRESSED) {
        if (boot_running()) return;
        memset(&TS, 0, sizeof TS);
        TS.down = true; TS.start = pt; TS.last = pt; TS.t0 = now; TS.tl = now;
        if (bubble_hit(pt) && pt.y >= 24) { TS.on_bub = true; bubble_press(pt); return; }
        float cx, cy; kobi_get_center(KOBI, &cx, &cy);
        TS.origin_x = cx - DESK_X; TS.origin_y = cy - DESK_Y;
        TS.on_kobi = hypotf(pt.x - cx, pt.y - cy) < kobi_radius(KOBI) + 20;
        if (TS.on_kobi) { extern void r43_mood_event(int ev); r43_mood_event(0); }   /* r4.3：摸 Kobi → 情绪（KM_EV_TOUCH） */
        if (!TS.on_kobi) kobi_look(KOBI, (pt.x - cx) / 140, (pt.y - cy) / 100, 1100, .35f);   /* 注意力：看向点按位置 */
    } else if (c == LV_EVENT_PRESSING && TS.down && TS.on_bub) {
        bubble_drag(pt);
    } else if (c == LV_EVENT_PRESSING && TS.down) {
        nav_vel_update(&TS.vx, &TS.vy, &TS.last, &TS.tl, pt, now);   /* r4.2：与原型 onDrag 同一估计（EMA .7/.3，px/ms） */
        float dx = pt.x - TS.start.x, dy = pt.y - TS.start.y;
        if (TS.sheet) { nav_sheet_drag(&PAGE_NOTIF, 1, dy, 0); return; }
        if (!TS.moved && !TS.lp && TS.on_kobi && now - TS.t0 > 450 && hypotf(dx, dy) < 8) { TS.lp = true; press_start(); }
        if (!TS.moved && hypotf(dx, dy) >= 12) {
            TS.moved = true;
            bubble_ui_nav();   /* r4.2：拖 Kobi / 跟手转场 / 下拉通知开始时气泡淡出 */
            if (TS.lp) { press_end(); TS.lp = false; }
            interrupt();
            float ax = fabsf(dx), ay = fabsf(dy);
            if (ay > ax && dy > 0 && TS.start.y < 24) { TS.sheet = true; nav_sheet_drag(&PAGE_NOTIF, 0, 0, 0); nav_sheet_drag(&PAGE_NOTIF, 1, dy, 0); return; }   /* 顶部边缘下拉：通知中心跟手（r4.2，原型 NC.dragOpen） */
            if (ay > ax && dy < 0) TS.tgt = "control";
            else if (ax >= ay && dx < 0) TS.tgt = "ai";
            else if (ax >= ay && dx > 0) TS.tgt = "apps";
            else TS.tgt = NULL;
            if (TS.tgt && !TS.on_kobi) nav_desk_begin(TS.tgt);
        }
        if (TS.moved && TS.on_kobi) {
            /* 拖 Kobi：Kobi 跟手（有阻尼），对应方向预显目标，不直接切页 */
            kobi_phys_t p = kobi_phys(KOBI);
            p.ox->x = p.ox->t = rubber(TS.origin_x + dx, -60.f, 60.f);
            p.oy->x = p.oy->t = rubber(TS.origin_y + dy, -50.f, 30.f);
            p.ox->v = p.oy->v = 0;
            kobi_cached(KOBI, true);
            TS.tgt=drag_target(dx,dy,TS.tgt);
            float raw = !TS.tgt ? 0 : !strcmp(TS.tgt, "ai") ? -dx : !strcmp(TS.tgt, "apps") ? dx : -dy;
            if (TS.tgt && raw >= 10) pv_show(TS.tgt, raw / drag_gate(TS.tgt,dx,dy,now-TS.tl>NAV_VEL_STALE_MS?0:drag_speed(TS.tgt,TS.vx,TS.vy))); else pv_hide();
            return;
        }
        if (TS.moved) {
            kobi_phys_t p = kobi_phys(KOBI);
            if (!TS.tgt) { p.oy->t = fminf(18, dy * .25f); return; }
            float raw = !strcmp(TS.tgt, "ai") ? -dx : !strcmp(TS.tgt, "apps") ? dx : -dy;
            float dist = !strcmp(TS.tgt, "ai") ? 150 : !strcmp(TS.tgt, "apps") ? 320 : 240;
            float pp = LV_CLAMP(-.08f, raw / dist, 1.04f); if (pp < 0) pp *= .3f;
            float st = fminf(1, fabsf(raw) / 90);
            bool ctl = !strcmp(TS.tgt, "control");
            *p.stretch_x = ctl ? 1 - .05f * st : 1 + .07f * st;
            *p.stretch_y = ctl ? 1 + .08f * st : 1 - .05f * st;
            *p.extra_rot = !strcmp(TS.tgt, "ai") ? -st * 4 : !strcmp(TS.tgt, "apps") ? st * 4 : 0;
            nav_desk_drag(pp);
        }
    } else if ((c == LV_EVENT_PRESS_LOST || c == LV_EVENT_INDEV_RESET) && TS.down) {
        /* r4.1（评审 2·桌面手势）：「丢失按压」单独处理 —— 输入被其他控件 / 顶部通知接管时不按松手提交导航：
         * 恢复 Kobi 形状与位置、关闭预显、已开始的跟手转场弹回桌面 */
        TS.down = false;
        if (TS.on_kobi) kobi_cached(KOBI, false);
        if (TS.on_bub) { TS.on_bub = false; bubble_cancel(); s_cancels++; return; }
        if (TS.sheet) { TS.sheet = false; nav_sheet_drag(&PAGE_NOTIF, 3, 0, 0); s_cancels++; return; }
        if (TS.lp) { press_end(); TS.lp = false; }
        kobi_phys_t p = kobi_phys(KOBI);
        p.ox->t = 0; p.oy->t = 0; *p.stretch_x = 1; *p.stretch_y = 1; *p.extra_rot = 0;
        pv_hide();
        if (nav_desk_active()) nav_desk_cancel();
        s_cancels++;
    } else if (c == LV_EVENT_RELEASED && TS.down) {
        TS.down = false;
        if (TS.on_kobi) kobi_cached(KOBI, false);
        if (TS.on_bub) { TS.on_bub = false; bubble_release(pt); return; }
        if (TS.sheet) { TS.sheet = false; nav_sheet_drag(&PAGE_NOTIF, 2, 0, TS.vy); return; }   /* 原型 main.js 顶边下拉：速度不做停顿归零 */
        if (now - TS.tl > NAV_VEL_STALE_MS) TS.vx = TS.vy = 0;   /* 停住再松手不算甩（原型 onDrag） */
        kobi_phys_t p = kobi_phys(KOBI);
        if (TS.lp) { press_end(); TS.lp = false; return; }
        if (!TS.moved) {
            if (TS.on_kobi && now - TS.t0 < 450) tap(pt.x, pt.y);
            return;
        }
        p.oy->t = 0; *p.stretch_x = 1; *p.stretch_y = 1; *p.extra_rot = 0; p.sx->v += .8f;
        if (TS.on_kobi) {
            p.ox->t = 0;
            float dx = pt.x - TS.start.x, dy = pt.y - TS.start.y;
            TS.tgt=drag_target(dx,dy,TS.tgt);
            float raw = !TS.tgt ? 0 : !strcmp(TS.tgt, "ai") ? -dx : !strcmp(TS.tgt, "apps") ? dx : -dy;
            const char *tg = TS.tgt; pv_hide();
            float speed=drag_speed(tg,TS.vx,TS.vy);
            if (tg && speed>-.35f && raw >= drag_gate(tg,dx,dy,speed)) { /* Transfer the current displacement without jumping 45% of a page. */
                float progress = !strcmp(tg, "ai") ? -p.ox->x / (DESK_X - AI_X) :
                    !strcmp(tg, "apps") ? p.ox->x / 320.f : -p.oy->x / 240.f;
                progress = LV_CLAMP(0.f, progress, 1.f);
                p.ox->x = p.oy->x = 0;
                nav_desk_begin(tg); nav_desk_drag(progress); nav_desk_release(progress,LV_CLAMP(.55f,speed,1.45f)); }
            else {
                p.ox->v=LV_CLAMP(-145.f,TS.vx*130.f,145.f);
                p.oy->v=LV_CLAMP(-125.f,TS.vy*115.f,125.f);
            }
            return;
        }
        if (TS.tgt) {
            float v = !strcmp(TS.tgt, "ai") ? -TS.vx : !strcmp(TS.tgt, "apps") ? TS.vx : -TS.vy;
            nav_desk_release(0, v);
        }
    }
}

static lv_obj_t *s_wall;
/* r4.0 壁纸：solid 纯色（默认，不画层）；grad 背景色 → 主题浅色的竖向渐变；art 暂以第三色渐变代替（不显示画作）。
 * 壁纸提亮：30 = 原样；> 30 向白（深色向浅灰）混合，< 30 向表面色压暗。只调背景，不加阴影 */
void desk_wallpaper_apply(void)
{
    if (!s_wall) return;
    extern int kapi_wallpaper(void), kapi_wall_lift(void);
    int wp = kapi_wallpaper(), lift = kapi_wall_lift();
    if (wp == 0 && lift == 30) { lv_obj_set_style_bg_opa(s_wall, LV_OPA_TRANSP, 0); return; }
    lv_color_t base = T.desk_bg;
    if (lift > 30) base = lv_color_mix(T.dark ? lv_color_hex(0x3A3846) : lv_color_white(), base, (uint8_t)((lift - 30) * 255 * 6 / 700));
    else if (lift < 30) base = lv_color_mix(T.sc_high, base, (uint8_t)((30 - lift) * 255 / 60));
    lv_obj_set_style_bg_color(s_wall, base, 0); lv_obj_set_style_bg_opa(s_wall, LV_OPA_COVER, 0);
    if (wp) { lv_obj_set_style_bg_grad_color(s_wall, lv_color_mix(wp == 1 ? T.primary_c : T.tertiary_c, base, 110), 0); lv_obj_set_style_bg_grad_dir(s_wall, LV_GRAD_DIR_VER, 0); }
    else lv_obj_set_style_bg_grad_dir(s_wall, LV_GRAD_DIR_NONE, 0);
}
static void deco_shape(lv_obj_t *parent, const char *kind, int size, int x, int y, int rot10, lv_color_t c)
{
    lv_obj_t *img = lv_image_create(parent);
    lv_image_set_src(img, m3_shape_img(kind, size));
    lv_obj_set_pos(img, x, y);
    lv_obj_set_style_image_recolor(img, c, 0);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    if (rot10) { lv_image_set_pivot(img, size / 2, size / 2); lv_image_set_rotation(img, rot10); }
}

static void create(lv_obj_t *root, void *param)
{
    (void)param;
    s_root = root;
    s_wall = kui_obj(root); lv_obj_set_size(s_wall, KUI_W, KUI_H); desk_wallpaper_apply();   /* r4.0 壁纸 / 壁纸提亮（默认与原来完全一样：不画） */
    /* 方案 B：四角极淡 M3E 形状点缀（远离 Kobi，不是光晕） */
    s_deco = kui_obj(root);
    lv_obj_set_size(s_deco, KUI_W, KUI_H);
    deco_shape(s_deco, "cookie9", 112, -44, -48, 120, T.dd_a);
    deco_shape(s_deco, "flower", 96, 320 + 30 - 96, 240 + 34 - 96, -80, T.dd_b);
    deco_shape(s_deco, "cookie12", 34, 320 - 28 - 34, 26, 0, T.dd_c);
    lv_obj_t *dot = kui_obj(s_deco);
    lv_obj_set_size(dot, 14, 14); lv_obj_set_pos(dot, 38, 240 - 44 - 14);
    lv_obj_set_style_radius(dot, 7, 0); lv_obj_set_style_bg_color(dot, T.dd_b, 0); lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(root, touch_ev, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(root, touch_ev, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(root, touch_ev, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(root, touch_ev, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(root, touch_ev, LV_EVENT_INDEV_RESET, NULL);   /* r4.1：输入被重置也按取消处理 */
    if (!s_sched) s_sched = lv_timer_create(sched_cb, 50, NULL);
    if (!s_imu_t) { imu_det_init(&s_imu); s_imu_t = lv_timer_create(imu_tick, 100, NULL); } else lv_timer_resume(s_imu_t);
    bubble_ui_attach(root);
}
static void destroy(void) { kobi_cached(KOBI, false); bubble_ui_detach(); s_wall = NULL; pv_hide(); if (s_imu_t) lv_timer_pause(s_imu_t); s_root = NULL; s_deco = NULL; }   /* 桌面不可见时不轮询 IMU（AI 页保持聆听状态，不受 IMU 影响） */

const kui_page_def_t PAGE_DESKTOP = {"desktop", create, destroy, false};
