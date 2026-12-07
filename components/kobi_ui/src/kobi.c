/* Kobi 角色组件（原型 src/kobi.js 的 Kobi 类）：弹簧物理层 + 引擎 + 自绘光栅化 */
#include "kui.h"
#include "kobi_engine.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TAU 6.28318530717958647692f

typedef struct { float a; spring_t s; bool on; } dent_t;

struct kobi_s {
    lv_obj_t *img;
    lv_image_dsc_t dsc;
    uint32_t *buf;
    rz_t rz;
    int size;
    kobi_engine_t eng;
    float clock;
    float x, y, s;
    bool running, visible;
    spring_t ox, oy, sx, sy, rot, inflate;
    dent_t dents[4];
    int base_expr;       /* 基础表情下标 */
    float breath_amp, breath_rate, extra_rot, stretch_x, stretch_y;
    float eye_pos[2][2]; int n_eye;
    lv_timer_t *expr_timer, *look_timer, *tick;
    int bbox_prev[4];
    bool dirty_pos;
    uint32_t last_ms;
};

kobi_t *KOBI;

static const struct { const char *k, *v; } EXPR_MAP[] = {
    {"calm", "neutre"}, {"happy", "heureux"}, {"curious", "curieux"}, {"puzzled", "confus"}, {"aggrieved", "triste"},
    {"surprised", "surpris"}, {"sleepy", "somnolent"}, {"shy", "timide"}, {"listen", "attentif"}, {"closed", "ferme"},
    {"joy", "hilare"}, {"excited", "excite"},
};
static int expr_idx(const char *id)
{
    for (unsigned i = 0; i < sizeof EXPR_MAP / sizeof EXPR_MAP[0]; i++) if (!strcmp(EXPR_MAP[i].k, id)) { id = EXPR_MAP[i].v; break; }
    int k = kobi_expr_index(id);
    return k < 0 ? 0 : k;
}

/* 性格参数（原型 PERSONA） */
typedef struct { float freq, spring, amp, hidden; } persona_t;
static const persona_t PERSONA[4] = {{.8f, .7f, .75f, .06f}, {1.3f, 1.25f, 1.12f, .08f}, {.62f, .85f, .8f, .05f}, {1.1f, 1.1f, 1.05f, .13f}};
static const persona_t *P(void) { int i = g_set.personality; return &PERSONA[i < 0 || i > 3 ? 1 : i]; }

static void deform(void *ud, float *r)
{
    kobi_t *k = (kobi_t *)ud;
    for (int d = 0; d < 4; d++) {
        dent_t *dn = &k->dents[d];
        if (!dn->on) continue;
        float dep = dn->s.x;
        if (fabsf(dep) < .0008f) continue;
        for (int i = 0; i < 64; i++) {
            float df = fmodf(fabsf((float)i / 64 * TAU - dn->a), TAU);
            if (df > 3.14159265f) df = TAU - df;
            float g1 = df / .62f, g2 = (3.14159265f - df) / .9f;
            r[i] *= 1 - dep * expf(-(g1 * g1)) + dep * .22f * expf(-(g2 * g2));
        }
    }
}

static void render(kobi_t *k);

static void tick_cb(lv_timer_t *t)
{
    kobi_t *k = (kobi_t *)lv_timer_get_user_data(t);
    uint32_t now = lv_tick_get();
    float dt = (now - k->last_ms) / 1000.f;
    k->last_ms = now;
    if (dt > .05f) dt = .05f;
    if (dt <= 0) dt = .001f;
    kobi_tick(k, dt);
}

void kobi_tick(kobi_t *k, float dt)
{
    if (!k->running || !k->visible) return;
    k->clock += dt;
    spring_t *ss[] = {&k->ox, &k->oy, &k->sx, &k->sy, &k->rot, &k->inflate};
    for (int i = 0; i < 6; i++) spring_step(ss[i], dt);
    for (int d = 0; d < 4; d++) if (k->dents[d].on) {
        spring_step(&k->dents[d].s, dt);
        if (fabsf(k->dents[d].s.x) <= .0008f && fabsf(k->dents[d].s.v) <= .01f) k->dents[d].on = false;
    }
    render(k);
}

kobi_t *kobi_create(lv_obj_t *parent, int size)
{
    kobi_t *k = (kobi_t *)calloc(1, sizeof(kobi_t));
    if (!k) return NULL;
    k->size = size;
    k->buf = (uint32_t *)lv_malloc((size_t)size * size * 4);
    if (!k->buf || !rz_init(&k->rz, size, size)) { lv_free(k->buf); free(k); return NULL; }
    memset(k->buf, 0, (size_t)size * size * 4);
    k->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    k->dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
    k->dsc.header.w = size; k->dsc.header.h = size; k->dsc.header.stride = size * 4;
    k->dsc.data = (const uint8_t *)k->buf; k->dsc.data_size = size * size * 4;
    k->img = lv_image_create(parent);
    lv_obj_remove_flag(k->img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(k->img, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_image_set_src(k->img, &k->dsc);
    kobi_engine_init(&k->eng, g_set.shape < 0 || g_set.shape > 5 ? 0 : g_set.shape, 0);
    k->eng.deform = deform; k->eng.deform_ud = k;
    k->clock = 1.5f; k->x = 160; k->y = 120; k->s = 1;
    k->ox = spring_mk(0, SPR_SOFT); k->oy = spring_mk(0, SPR_SOFT);
    k->sx = spring_mk(1, 420, .62f); k->sy = spring_mk(1, 420, .62f);
    k->rot = spring_mk(0, 200, .68f); k->inflate = spring_mk(1, 360, .6f);
    k->breath_amp = 1; k->breath_rate = 1; k->stretch_x = 1; k->stretch_y = 1;
    k->running = true; k->visible = true;
    k->bbox_prev[0] = 9999;
    k->last_ms = lv_tick_get();
    k->tick = lv_timer_create(tick_cb, 33, k);   /* 约 30fps：SPI 屏带宽与 CPU 的折中 */
    render(k);
    return k;
}

/* 静态小样（外观选择格子用）：直接定形、渲染一帧后暂停计时器，不占 CPU */
kobi_t *kobi_create_static(lv_obj_t *parent, int size, int shape, float cx, float cy)
{
    kobi_t *k = kobi_create(parent, size);
    if (!k) return NULL;
    kobi_engine_init(&k->eng, shape, 0);
    k->eng.deform = deform; k->eng.deform_ud = k;
    k->x = cx; k->y = cy;
    render(k);
    kobi_set_running(k, false);
    return k;
}

void kobi_destroy(kobi_t *k)
{
    if (!k) return;
    if (k->tick) lv_timer_delete(k->tick);
    if (k->expr_timer) lv_timer_delete(k->expr_timer);
    if (k->look_timer) lv_timer_delete(k->look_timer);
    lv_obj_delete(k->img);
    lv_image_cache_drop(&k->dsc);
    rz_free(&k->rz);
    lv_free(k->buf);
    free(k);
}

void kobi_set_pos(kobi_t *k, float x, float y, float s) { k->x = x; k->y = y; k->s = s; k->dirty_pos = true; }
void kobi_get_center(kobi_t *k, float *x, float *y) { *x = k->x + k->ox.x; *y = k->y + k->oy.x; }
float kobi_unit_scale(kobi_t *k) { return k->size / 316.f * k->s; }
float kobi_radius(kobi_t *k) { return k->size * 100.f / 316.f * k->s; }
void kobi_set_running(kobi_t *k, bool on) { k->running = on; if (on) { k->last_ms = lv_tick_get(); lv_timer_resume(k->tick); } else lv_timer_pause(k->tick); }
void kobi_set_visible(kobi_t *k, bool on)
{
    k->visible = on;
    if (on) { lv_obj_remove_flag(k->img, LV_OBJ_FLAG_HIDDEN); k->last_ms = lv_tick_get(); render(k); }
    else lv_obj_add_flag(k->img, LV_OBJ_FLAG_HIDDEN);
}
void kobi_set_shape(kobi_t *k, int idx) { kobi_engine_set_shape(&k->eng, idx, k->clock); }
void kobi_theme_changed(kobi_t *k) { render(k); }

static void expr_restore(lv_timer_t *t)
{
    kobi_t *k = (kobi_t *)lv_timer_get_user_data(t);
    k->expr_timer = NULL;
    kobi_engine_set_expr(&k->eng, &KOBI_EXPRS[k->base_expr], k->base_expr, k->clock);
}
static void after(lv_timer_t **slot, int ms, lv_timer_cb_t cb, void *ud)
{
    if (*slot) { lv_timer_delete(*slot); *slot = NULL; }
    if (ms <= 0) return;
    *slot = lv_timer_create(cb, ms, ud);
    lv_timer_set_repeat_count(*slot, 1);
    lv_timer_set_auto_delete(*slot, true);
}

void kobi_expr(kobi_t *k, const char *id, int hold)
{
    int e = expr_idx(id);
    kobi_engine_set_expr(&k->eng, &KOBI_EXPRS[e], e, k->clock);
    if (k->expr_timer) { lv_timer_delete(k->expr_timer); k->expr_timer = NULL; }
    if (hold) after(&k->expr_timer, hold, expr_restore, k);
}
void kobi_set_base(kobi_t *k, const char *id)
{
    k->base_expr = expr_idx(id);
    kobi_engine_set_expr(&k->eng, &KOBI_EXPRS[k->base_expr], k->base_expr, k->clock);
}
static void look_off_cb(lv_timer_t *t) { kobi_t *k = (kobi_t *)lv_timer_get_user_data(t); k->look_timer = NULL; kobi_engine_set_look(&k->eng, NULL, k->clock, .6f); }
void kobi_look(kobi_t *k, float dx, float dy, int ms, float morph)
{
    kobi_expr_t ex; kobi_engine_expr_now(&k->eng, k->clock, &ex);
    /* 原型：以当前表情目标视线为基准 */
    const kobi_gaze_t *g = &k->eng.expr.gaze; (void)ex;
    kobi_look_t lk = {g->yaw - dx * 22, g->pitch - dy * 16, 1, 0, .3f};
    kobi_engine_set_look(&k->eng, &lk, k->clock, morph);
    if (k->look_timer) { lv_timer_delete(k->look_timer); k->look_timer = NULL; }
    if (ms) after(&k->look_timer, ms, look_off_cb, k);
}
void kobi_look_off(kobi_t *k, float morph)
{
    if (k->look_timer) { lv_timer_delete(k->look_timer); k->look_timer = NULL; }
    kobi_engine_set_look(&k->eng, NULL, k->clock, morph);
}
void kobi_blink(kobi_t *k) { k->eng.blink_at = k->clock; }
void kobi_dent(kobi_t *k, float angle, float depth)
{
    int slot = -1;
    for (int i = 0; i < 4; i++) if (!k->dents[i].on) { slot = i; break; }
    if (slot < 0) { memmove(&k->dents[0], &k->dents[1], sizeof(dent_t) * 3); slot = 3; }
    dent_t *d = &k->dents[slot];
    d->on = true; d->a = angle; d->s = spring_mk(0, 520 * P()->spring, .55f); d->s.v = depth * 28;
}

/* ---- 带身体动作的情绪表达（原型 emote） ---- */
typedef struct { kobi_t *k; int what; } ktask_t;
static void emote_later(lv_timer_t *t)
{
    ktask_t *tk = (ktask_t *)lv_timer_get_user_data(t);
    kobi_t *k = tk->k;
    switch (tk->what) {
    case 0: k->rot.t = 0; break;
    case 1: k->sy.t = 1; k->sx.t = 1; break;
    case 2: k->breath_rate = 1; break;
    case 3: k->inflate.t = 1; break;
    default: break;
    }
    lv_free(tk);
}
static void later(kobi_t *k, int ms, int what)
{
    ktask_t *tk = (ktask_t *)lv_malloc(sizeof(ktask_t));
    tk->k = k; tk->what = what;
    lv_timer_t *t = lv_timer_create(emote_later, ms, tk);
    lv_timer_set_repeat_count(t, 1);
}
static void curious_rot(lv_timer_t *t) { ktask_t *tk = (ktask_t *)lv_timer_get_user_data(t); tk->k->rot.t = (tk->what ? 1 : -1) * 7 * P()->amp; lv_free(tk); }

void kobi_emote(kobi_t *k, const char *kind, int hold)
{
    float a = P()->amp;
    kobi_expr(k, kind, hold);
    int bh = hold ? hold : 1800;
    if (!strcmp(kind, "happy")) { k->oy.v += -60 * a; k->sy.v += 1.4f * a; k->sx.v += -.8f * a; }
    else if (!strcmp(kind, "curious")) {
        int side = rand() % 2;
        kobi_look(k, (side ? 1 : -1) * .8f, -.2f, 1200, .32f);
        ktask_t *tk = (ktask_t *)lv_malloc(sizeof(ktask_t)); tk->k = k; tk->what = side;
        lv_timer_t *t = lv_timer_create(curious_rot, 260, tk); lv_timer_set_repeat_count(t, 1);
        later(k, bh, 0);
    }
    else if (!strcmp(kind, "puzzled")) { k->rot.t = (rand() % 2 ? -1 : 1) * 6 * a; later(k, bh, 0); }
    else if (!strcmp(kind, "aggrieved")) { kobi_look(k, 0, .7f, bh, .32f); k->sy.t = .95f; k->sx.t = 1.02f; later(k, bh, 1); }
    else if (!strcmp(kind, "surprised")) { k->inflate.v += 2.2f * a; kobi_blink(k); }
    else if (!strcmp(kind, "sleepy")) { k->breath_rate = .6f; later(k, bh, 2); }
    else if (!strcmp(kind, "shy")) { kobi_look(k, rand() % 2 ? 1 : -1, .35f, bh, .32f); k->inflate.t = .95f; later(k, (int)(bh * .7f), 3); }
}

kobi_phys_t kobi_phys(kobi_t *k)
{
    kobi_phys_t p = {&k->ox, &k->oy, &k->sx, &k->sy, &k->rot, &k->inflate, &k->stretch_x, &k->stretch_y, &k->extra_rot, &k->breath_rate};
    return p;
}

void kobi_press_expr(kobi_t *k, bool on)
{
    if (on) {
        kobi_expr_t x = KOBI_EXPRS[0];
        x.eyes[0] = (kobi_eye_t){.2f, .42f, 0, .45f}; x.eyes[1] = x.eyes[0];
        kobi_engine_set_expr(&k->eng, &x, -1, k->clock);
    } else kobi_engine_set_expr(&k->eng, &KOBI_EXPRS[k->base_expr], k->base_expr, k->clock);
}

bool kobi_near_eye(kobi_t *k, float lx, float ly, float r)
{
    for (int i = 0; i < k->n_eye; i++) if (hypotf(k->eye_pos[i][0] - lx, k->eye_pos[i][1] - ly) < r) return true;
    return false;
}

/* ---------------- 渲染 ---------------- */
static void capsule(float w, float h, float *xy, int *n)
{
    float hw = (w < .01f ? .01f : w) / 2, hh = (h < .01f ? .01f : h) / 2, r = hw < hh ? hw : hh;
    const int seg = 7;
    float cx[4] = {hw - r, -hw + r, -hw + r, hw - r}, cy[4] = {hh - r, hh - r, -hh + r, -hh + r};
    int m = 0;
    for (int q = 0; q < 4; q++) {
        for (int i = 0; i <= seg; i++) {
            float a = (q * 90 + 90.f * i / seg) * 3.14159265f / 180.f;
            xy[2 * m] = cx[q] + cosf(a) * r; xy[2 * m + 1] = cy[q] + sinf(a) * r; m++;
        }
    }
    *n = m;
}

static void render(kobi_t *k)
{
    if (!k->visible) return;
    kobi_frame_t f;
    kobi_engine_sample(&k->eng, k->clock, &f);
    float br = 1 + .011f * k->breath_amp * sinf(k->clock * k->breath_rate * TAU / 4.1f);
    float sx = k->sx.x * k->stretch_x * k->inflate.x, sy = k->sy.x * k->stretch_y * k->inflate.x * br;
    float rot = (k->rot.x + k->extra_rot) * 3.14159265f / 180.f, cr = cosf(rot), sr = sinf(rot);
    float px = k->size / 316.f * k->s;
    /* 图像左上角取整，剩余的亚像素偏移放进光栅化 */
    float cxs = k->x + k->ox.x, cys = k->y + k->oy.x;
    int ix = (int)floorf(cxs - k->size / 2.f), iy = (int)floorf(cys - k->size / 2.f);
    float lx0 = cxs - ix, ly0 = cys - iy;
#define TX(u, v, OX, OY) do { float _x = (u) * sx, _y = ((v) - 96) * sy; float _rx = _x * cr - _y * sr, _ry = _x * sr + _y * cr + 96; OX = lx0 + _rx * px; OY = ly0 + _ry * px; } while (0)
    /* 清空上一帧区域 */
    if (k->bbox_prev[0] <= k->bbox_prev[2]) {
        for (int y = k->bbox_prev[1]; y <= k->bbox_prev[3]; y++)
            memset(k->buf + (size_t)y * k->size + k->bbox_prev[0], 0, (size_t)(k->bbox_prev[2] - k->bbox_prev[0] + 1) * 4);
    }
    float body[64 * 2], flat[64 * 5 * 2];
    for (int i = 0; i < 64; i++) TX(f.body[2 * i], f.body[2 * i + 1], body[2 * i], body[2 * i + 1]);
    int n = catmull_flatten(body, 64, flat, 5);
    int bb[4] = {k->size, k->size, -1, -1};
    rz_poly(&k->rz, flat, n);
    rz_fill_argb(&k->rz, k->buf, T.kobi_body, 1.f, bb);
    k->n_eye = 0;
    for (int e = 0; e < f.n_eyes; e++) {
        float cap[64], pts[64]; int m;
        capsule(f.eyes[e].w, f.eyes[e].h, cap, &m);
        const float *M = f.eyes[e].m;
        for (int i = 0; i < m; i++) {
            float u = M[0] * cap[2 * i] + M[2] * cap[2 * i + 1] + M[4];
            float v = M[1] * cap[2 * i] + M[3] * cap[2 * i + 1] + M[5];
            TX(u, v, pts[2 * i], pts[2 * i + 1]);
        }
        rz_poly(&k->rz, pts, m);
        rz_fill_argb(&k->rz, k->buf, T.kobi_eye, f.eyes[e].alpha, bb);
        k->eye_pos[k->n_eye][0] = M[4]; k->eye_pos[k->n_eye][1] = M[5]; k->n_eye++;
    }
#undef TX
    lv_image_cache_drop(&k->dsc);
    int ox = (int)lv_obj_get_x(k->img), oy = (int)lv_obj_get_y(k->img);
    if (ox != ix || oy != iy) {
        lv_obj_set_pos(k->img, ix, iy);   /* 位置变化：LVGL 自动重绘新旧区域 */
    } else {
        /* 只重绘旧/新内容的并集 */
        int u0 = bb[0], u1 = bb[1], u2 = bb[2], u3 = bb[3];
        if (k->bbox_prev[0] <= k->bbox_prev[2]) {
            if (k->bbox_prev[0] < u0) u0 = k->bbox_prev[0];
            if (k->bbox_prev[1] < u1) u1 = k->bbox_prev[1];
            if (k->bbox_prev[2] > u2) u2 = k->bbox_prev[2];
            if (k->bbox_prev[3] > u3) u3 = k->bbox_prev[3];
        }
        if (u0 <= u2) {
            lv_area_t a;
            lv_obj_get_coords(k->img, &a);
            lv_area_t r = {a.x1 + u0, a.y1 + u1, a.x1 + u2, a.y1 + u3};
            lv_obj_invalidate_area(k->img, &r);
        }
    }
    memcpy(k->bbox_prev, bb, sizeof bb);
}
