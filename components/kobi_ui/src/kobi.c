/* Kobi 角色组件（原型 src/kobi.js 的 Kobi 类）：弹簧物理层 + 引擎 + 自绘光栅化 */
#include "kui.h"
#include "kobi_engine.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TAU 6.28318530717958647692f

typedef struct { float a; spring_t s; bool on; } dent_t;

struct kobi_s {
    lv_obj_t *img, *clip;
    lv_image_dsc_t dsc;
    uint32_t *buf;
    rz_t rz;
    int size;            /* 比例基准（身体直径 ≈ 0.63 × size） */
    int cs;              /* r3：画布边长 = size × 1.25，给头顶 / 侧面的装饰留空间 */
    int deco;            /* -2 跟随设置；-1 无；0..14 固定（装饰选择页预览用） */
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
    bool cached;
    float raster_scale;
    int last_scale;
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
    { extern int kapi_anim_speed(void); dt = dt * kapi_anim_speed() / 100.f; }   /* r4.0 动画速度 75/100/125% */
    kobi_tick(k, dt);
}

void kobi_tick(kobi_t *k, float dt)
{
    if (!k->running || !k->visible || k->cached) return;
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
    k->size = size; k->deco = -2;
    int cs = k->cs = (size * 5 / 4 + 1) & ~1;
    k->buf = (uint32_t *)lv_malloc((size_t)cs * cs * 4);
    if (!k->buf || !rz_init(&k->rz, cs, cs)) { lv_free(k->buf); free(k); return NULL; }
    memset(k->buf, 0, (size_t)cs * cs * 4);
    k->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    k->dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
    k->dsc.header.w = cs; k->dsc.header.h = cs; k->dsc.header.stride = cs * 4;
    k->dsc.data = (const uint8_t *)k->buf; k->dsc.data_size = cs * cs * 4;
    k->clip = kui_obj(parent);
    lv_obj_add_flag(k->clip, LV_OBJ_FLAG_IGNORE_LAYOUT);
    k->img = lv_image_create(k->clip);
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
    k->x = cx; k->y = cy; k->deco = -1;   /* 形状小样不戴装饰 */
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
    lv_obj_delete(k->clip);
    lv_image_cache_drop(&k->dsc);
    rz_free(&k->rz);
    lv_free(k->buf);
    free(k);
}

/* Only move the visible rectangle. The child keeps the original ARGB stride. */
static void place(kobi_t *k)
{
    const int *b = k->bbox_prev;
    if (b[0] > b[2]) return;
    int x = (int)floorf(k->x + k->ox.x - k->cs / 2.f);
    int y = (int)floorf(k->y + k->oy.x - k->cs / 2.f);
    int scale = k->raster_scale > 0 ? (int)lroundf(256.f*k->s/k->raster_scale) : 256;
    int c = k->cs / 2;
    int l = b[0], t = b[1], r = b[2], bot = b[3];
    if (scale != 256) {
        l = c + (int)floorf((l-c)*scale/256.f)-2;
        t = c + (int)floorf((t-c)*scale/256.f)-2;
        r = c + (int)ceilf((r+1-c)*scale/256.f)+1;
        bot = c + (int)ceilf((bot+1-c)*scale/256.f)+1;
    }
    if (lv_image_get_scale(k->img) != scale) lv_image_set_scale(k->img,scale);
    if (!k->cached || scale!=256 || k->last_scale!=scale) {
        lv_obj_set_size(k->clip,r-l+1,bot-t+1);
        lv_obj_set_pos(k->img,-l,-t);
        k->last_scale=scale;
    }
    if (k->cached) {
        /* Invalidate old and new footprints together when one DMA strip can hold both. */
        lv_area_t old, parent;
        lv_obj_get_coords(k->clip,&old);
        lv_obj_get_coords(lv_obj_get_parent(k->clip),&parent);
        lv_area_t dirty = {LV_MIN(old.x1,parent.x1+x+l), LV_MIN(old.y1,parent.y1+y+t),
                           LV_MAX(old.x2,parent.x1+x+r), LV_MAX(old.y2,parent.y1+y+bot)};
        if ((old.x1 != parent.x1+x+l || old.y1 != parent.y1+y+t) &&
            lv_area_get_size(&dirty) <= 240*52) lv_obj_invalidate_area(lv_obj_get_parent(k->clip),&dirty);
    }
    lv_obj_set_pos(k->clip, x+l, y+t);
}
void kobi_cached(kobi_t *k, bool on)
{
    if (!k) return;
    if (on) place(k);
    else if (k->cached) { k->last_ms = lv_tick_get(); lv_timer_ready(k->tick); }
    k->cached = on;
}
void kobi_set_pos(kobi_t *k, float x, float y, float s)
{
    k->x = x; k->y = y; k->s = s;
    if (k->cached) place(k);
}
void kobi_get_center(kobi_t *k, float *x, float *y) { *x = k->x + k->ox.x; *y = k->y + k->oy.x; }
float kobi_unit_scale(kobi_t *k) { return k->size / 316.f * k->s; }
float kobi_radius(kobi_t *k) { return k->size * 100.f / 316.f * k->s; }
void kobi_set_running(kobi_t *k, bool on) { k->running = on; if (on) { k->last_ms = lv_tick_get(); lv_timer_resume(k->tick); } else lv_timer_pause(k->tick); }
void kobi_set_visible(kobi_t *k, bool on)
{
    k->visible = on;
    if (on) { lv_obj_remove_flag(k->clip, LV_OBJ_FLAG_HIDDEN); k->last_ms = lv_tick_get(); render(k); }
    else lv_obj_add_flag(k->clip, LV_OBJ_FLAG_HIDDEN);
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

/* ---------------- 角色装饰合成（RGB565A8 贴纸 → ARGB8888 画布，双线性采样，非预乘 src-over，无阴影） ---------------- */
#include "kobi_deco.h"
#include "kwardrobe.h"
int kobi_deco_current(kobi_t *k) { return k->deco >= -1 ? k->deco : g_set.deco - 1; }
void kobi_set_deco(kobi_t *k, int idx) { k->deco = idx; render(k); }
static inline void deco_px(const kobi_deco_t *d, int x, int y, float *r, float *g, float *b, float *a)
{
    if (x < 0 || y < 0 || x >= d->w || y >= d->h) { *a = 0; *r = *g = *b = 0; return; }
    size_t i = (size_t)y * d->w + x;
    uint16_t c = (uint16_t)(d->map[2 * i] | (d->map[2 * i + 1] << 8));
    *a = d->map[(size_t)d->w * d->h * 2 + i] / 255.f;
    *r = ((c >> 11) & 31) * (255.f / 31); *g = ((c >> 5) & 63) * (255.f / 63); *b = (c & 31) * (255.f / 31);
}
/* Intersect the current body outline with a vertical/horizontal line in unscaled Kobi units.
 * This is only done once per selected seasonal decoration, never in the pixel loop.
 * Legacy stickers retain their original positions exactly. */
static bool deco_slice(const float *body, bool vertical, float at, float *lo, float *hi)
{
    unsigned a = vertical ? 0 : 1, b = 1 - a;
    bool found = false;
    for (unsigned i = 0, j = 63; i < 64; j = i++) {
        float a0 = body[2 * j + a], a1 = body[2 * i + a];
        if (a0 == a1 || (at < a0 && at < a1) || (at > a0 && at > a1)) continue;
        float b0 = body[2 * j + b], b1 = body[2 * i + b];
        float v = b0 + (b1 - b0) * ((at - a0) / (a1 - a0));
        if (!found) { *lo = *hi = v; found = true; }
        else { if (v < *lo) *lo = v; if (v > *hi) *hi = v; }
    }
    return found;
}
static void deco_season_anchor(const float *body, unsigned seasonal, float *x, float *y, float *scale)
{
    unsigned top_i = 0;
    float bottom = body[1];
    for (unsigned i = 1; i < 64; ++i) {
        if (body[2 * i + 1] < body[2 * top_i + 1]) top_i = i;
        if (body[2 * i + 1] > bottom) bottom = body[2 * i + 1];
    }
    float top = body[2 * top_i + 1], tip_x = body[2 * top_i];
    if (seasonal == 2 || seasonal == 4) { /* Scarf and pin stay on the lower body. */
        float t = seasonal == 2 ? .80f : .75f;
        *y = top + (bottom - top) * t;
        float left, right;
        if (deco_slice(body, false, *y, &left, &right)) {
            float span = right - left;
            if (seasonal == 2) {
                *x = (left + right) * .5f - 4.f;
                *scale = LV_CLAMP(.66f, span / 162.f, 1.05f);
            } else *x = left + span * .16f;
        }
        return;
    }
    /* The caps sit into the outline. Hair clips hug the edge; narrow/pointed shapes
       move the clip towards the crown rather than leaving it floating beside it. */
    float edge, far;
    bool cap = seasonal == 0 || seasonal == 3;
    float depth = cap ? 11.f : 1.f;
    for (unsigned try = 0; try < 3; ++try) {
        if (deco_slice(body, true, *x, &edge, &far) && edge <= top + 30.f) {
            *y = edge + depth;
            return;
        }
        *x = (*x + tip_x) * .5f;
    }
    *x = tip_x;
    *y = top + depth;
}
static void deco_draw(kobi_t *k, const float *body, float sx, float sy, float cr, float sr, float px, float lx0, float ly0, int *bb)
{
    int di = kobi_deco_current(k);
    const kobi_deco_t *d;
    const kw_item_t *item = NULL;
    const uint8_t *bitmap = k->deco < -1 ? kw_active(&item) : NULL;
    kobi_deco_t custom;
    if (bitmap && item) {
        custom = (kobi_deco_t){ .map = bitmap, .w = KW_SIDE, .h = KW_SIDE, .w_units = item->width,
                               .ax = .5f, .ay = .5f, .px = item->x, .py = item->y, .rot = item->rotation };
        d = &custom; di = -1;
    } else {
        if (di < 0 || di >= KOBI_DECO_N) return;
        d = &KOBI_DECOS[di];
    }
    float anchor_x = d->px, anchor_y = d->py, scale_adjust = 1.f;
    if (di >= KOBI_DECO_BASE)
        deco_season_anchor(body, (unsigned)(di - KOBI_DECO_BASE), &anchor_x, &anchor_y, &scale_adjust);
    float upp = scale_adjust * d->w_units / d->w, dr = d->rot * 3.14159265f / 180.f, dc = cosf(dr), ds = sinf(dr);
    /* 贴纸像素 (x,y) → 画布坐标：先放到身体坐标（单位），再走与身体相同的变换（以脚底 v=96 为挤压与旋转支点） */
#define FWD(X, Y, OX, OY) do { float _ux = ((X) - d->ax * d->w) * upp, _uy = ((Y) - d->ay * d->h) * upp; \
        float _u = anchor_x + _ux * dc - _uy * ds, _v = anchor_y + _ux * ds + _uy * dc; \
        float _x = _u * sx, _y = (_v - 96) * sy; float _rx = _x * cr - _y * sr, _ry = _x * sr + _y * cr + 96; \
        OX = lx0 + _rx * px; OY = ly0 + _ry * px; } while (0)
    float o0x, o0y, o1x, o1y, o2x, o2y, o3x, o3y;
    FWD(0, 0, o0x, o0y); FWD(1, 0, o1x, o1y); FWD(0, 1, o2x, o2y); FWD(d->w, d->h, o3x, o3y);
#undef FWD
    float a = o1x - o0x, b = o2x - o0x, c = o1y - o0y, e = o2y - o0y, det = a * e - b * c;
    if (fabsf(det) < 1e-6f) return;
    float ia = e / det, ib = -b / det, ic = -c / det, ie = a / det;   /* 逆矩阵 */
    float cx[4] = {o0x, o0x + a * d->w, o0x + b * d->h, o3x}, cy[4] = {o0y, o0y + c * d->w, o0y + e * d->h, o3y};
    float mnx = cx[0], mxx = cx[0], mny = cy[0], mxy = cy[0];
    for (int i = 1; i < 4; i++) { mnx = fminf(mnx, cx[i]); mxx = fmaxf(mxx, cx[i]); mny = fminf(mny, cy[i]); mxy = fmaxf(mxy, cy[i]); }
    int x0 = (int)floorf(mnx) - 1, x1 = (int)ceilf(mxx) + 1, y0 = (int)floorf(mny) - 1, y1 = (int)ceilf(mxy) + 1;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > k->cs - 1) x1 = k->cs - 1; if (y1 > k->cs - 1) y1 = k->cs - 1;
    float scale = sqrtf(fabsf(det));            /* 每个贴纸像素在画布上的边长 */
    int ss = scale < .55f ? 2 : 1;              /* 缩得很小时 2×2 超采样，避免小尺寸 Kobi 上的锯齿 */
    /* r4.3.1：逐像素部分改定点（C5 是 rv32imac 无 FPU，浮点全靠软件模拟）。u/v 沿 x 线性变化：每行每个子采样点只算一次浮点起点，
     * 之后按 Q16 步进；双线性权重 Q16，alpha 加权后右移 8 位，颜色和用 32 位整数（最大 255×65280×16 < 2^32）。与浮点版差 ≤ 1（8 位）。 */
    const int32_t du = (int32_t)lroundf(ia * 65536.f), dv = (int32_t)lroundf(ic * 65536.f);
    const int32_t UMIN = -65536, VMIN = -65536, UMAX = d->w * 65536, VMAX = d->h * 65536;
    const uint8_t *amap = d->map + (size_t)d->w * d->h * 2;
    for (int y = y0; y <= y1; y++) {
        uint32_t *row = k->buf + (size_t)y * k->cs;
        int32_t u0[4], v0[4]; int nsub = 0;
        for (int sy2 = 0; sy2 < ss; sy2++) for (int sx2 = 0; sx2 < ss; sx2++) {
            float qx = x0 + (sx2 + .5f) / ss - o0x, qy = y + (sy2 + .5f) / ss - o0y;
            u0[nsub] = (int32_t)lroundf((ia * qx + ib * qy - .5f) * 65536.f);
            v0[nsub] = (int32_t)lroundf((ic * qx + ie * qy - .5f) * 65536.f); nsub++;
        }
        for (int x = x0; x <= x1; x++) {
            uint32_t R = 0, G = 0, B = 0, A = 0;
            int32_t step = x - x0;
            for (int q = 0; q < nsub; q++) {
                int32_t u = u0[q] + du * step, v = v0[q] + dv * step;
                if (u < UMIN || v < VMIN || u > UMAX || v > VMAX) continue;
                int iu = u >> 16, iv = v >> 16; uint32_t fu = (uint32_t)u & 0xFFFF, fv = (uint32_t)v & 0xFFFF;
                uint32_t w4[4] = {(uint32_t)(((uint64_t)(65536 - fu) * (65536 - fv)) >> 16), (uint32_t)(((uint64_t)fu * (65536 - fv)) >> 16),
                                  (uint32_t)(((uint64_t)(65536 - fu) * fv) >> 16), (uint32_t)(((uint64_t)fu * fv) >> 16)};
                for (int t = 0; t < 4; t++) {
                    int tx = iu + (t & 1), ty = iv + (t >> 1);
                    if (tx < 0 || ty < 0 || tx >= d->w || ty >= d->h || !w4[t]) continue;
                    size_t pi = (size_t)ty * d->w + tx;
                    uint32_t a8 = amap[pi]; if (!a8) continue;
                    uint16_t c = (uint16_t)(d->map[2 * pi] | (d->map[2 * pi + 1] << 8));
                    uint32_t wa = (w4[t] * a8) >> 8;             /* ≤ 65280 */
                    uint32_t r8 = ((c >> 11) & 31) * 255 / 31, g8 = ((c >> 5) & 63) * 255 / 63, b8 = (c & 31) * 255 / 31;
                    A += wa; R += r8 * wa; G += g8 * wa; B += b8 * wa;
                }
            }
            /* A 以 256×255 为 1.0（每个子采样）；原阈值 0.004 → 261 × 子采样数 */
            if (A < (uint32_t)(261 * nsub)) continue;
            uint32_t sa = (A + 128u * nsub) / (256u * nsub); if (sa > 255) sa = 255;
            uint32_t cr8 = R / A, cg8 = G / A, cb8 = B / A;
            uint32_t p = row[x], da = p >> 24;
            if (da == 0 || sa >= 255) row[x] = (sa << 24) | (cr8 << 16) | (cg8 << 8) | cb8;
            else {
                uint32_t oa = sa + da * (255 - sa) / 255, wr = sa * 255, wd = da * (255 - sa), den = wr + wd;
                uint32_t pr = (p >> 16) & 255, pg = (p >> 8) & 255, pb = p & 255;
                row[x] = (oa << 24) | ((cr8 * wr + pr * wd) / den << 16) | ((cg8 * wr + pg * wd) / den << 8) | ((cb8 * wr + pb * wd) / den);
            }
            if (x < bb[0]) bb[0] = x; if (x > bb[2]) bb[2] = x; if (y < bb[1]) bb[1] = y; if (y > bb[3]) bb[3] = y;
        }
    }
}

uint32_t g_kobi_rend_us, g_kobi_rend_n, g_kobi_rend_max;   /* r4.3.1 性能日志：Kobi 软件光栅化耗时 */
static void render_body(kobi_t *k);
static void render(kobi_t *k)
{
    if (!k->visible) return;
    uint32_t t0 = hal_us();
    render_body(k);
    uint32_t us = hal_us() - t0;
    g_kobi_rend_us += us; g_kobi_rend_n++; if (us > g_kobi_rend_max) g_kobi_rend_max = us;
}
static void render_body(kobi_t *k)
{
    kobi_frame_t f;
    kobi_engine_sample(&k->eng, k->clock, &f);
    float br = 1 + .011f * k->breath_amp * sinf(k->clock * k->breath_rate * TAU / 4.1f);
    float sx = k->sx.x * k->stretch_x * k->inflate.x, sy = k->sy.x * k->stretch_y * k->inflate.x * br;
    float rot = (k->rot.x + k->extra_rot) * 3.14159265f / 180.f, cr = cosf(rot), sr = sinf(rot);
    float px = k->size / 316.f * k->s;
    /* 图像左上角取整，剩余的亚像素偏移放进光栅化 */
    float cxs = k->x + k->ox.x, cys = k->y + k->oy.x;
    int ix = (int)floorf(cxs - k->cs / 2.f), iy = (int)floorf(cys - k->cs / 2.f);
    float lx0 = cxs - ix, ly0 = cys - iy;
#define TX(u, v, OX, OY) do { float _x = (u) * sx, _y = ((v) - 96) * sy; float _rx = _x * cr - _y * sr, _ry = _x * sr + _y * cr + 96; OX = lx0 + _rx * px; OY = ly0 + _ry * px; } while (0)
    /* 清空上一帧区域 */
    if (k->bbox_prev[0] <= k->bbox_prev[2]) {
        for (int y = k->bbox_prev[1]; y <= k->bbox_prev[3]; y++)
            memset(k->buf + (size_t)y * k->cs + k->bbox_prev[0], 0, (size_t)(k->bbox_prev[2] - k->bbox_prev[0] + 1) * 4);
    }
    float body[64 * 2], flat[64 * 5 * 2];
    for (int i = 0; i < 64; i++) TX(f.body[2 * i], f.body[2 * i + 1], body[2 * i], body[2 * i + 1]);
    int n = catmull_flatten(body, 64, flat, 5);
    int bb[4] = {k->cs, k->cs, -1, -1};
    rz_poly(&k->rz, flat, n);
    rz_fill_argb(&k->rz, k->buf, T.kobi_body, 1.f, bb);
    /* 角色装饰：画在身体之上、眼睛之下 —— 眨眼和眼睛移动永远不被遮挡；随呼吸、弹跳、挤压、旋转、拖动一起变换 */
    deco_draw(k, f.body, sx, sy, cr, sr, px, lx0, ly0, bb);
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
    memcpy(k->bbox_prev, bb, sizeof bb);
    if (bb[0] > bb[2] || bb[1] > bb[3]) {
        lv_obj_set_size(k->clip, 0, 0);
        return;
    }
    k->raster_scale = k->s;
    place(k);
    lv_obj_invalidate(k->clip);
}
