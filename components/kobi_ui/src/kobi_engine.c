/* Kobi 角色引擎 C 移植（来源：kobi-pin.html bloub 引擎 / 原型 src/engine.js，idle 状态） */
#include "kobi_engine.h"
#include <math.h>
#include <string.h>
#include <stdint.h>

#define TAU 6.28318530717958647692f
static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static inline float ease_out_quint(float t) { float u = 1 - t; return 1 - u * u * u * u * u; }
static inline float deg(float d) { return d * 3.14159265358979f / 180.f; }

static float COSV[KOBI_SAMPLES], SINV[KOBI_SAMPLES];
static float BLINKS[512];
static int N_BLINKS;
static const float BLINK_DUR = .18f;
static const kobi_gaze_t REST_GAZE = {28.49f, 28.62f, -13.f};
static const float EYE_SPLIT = 15.46f;

/* mulberry32（与 JS createRng 相同） */
static uint32_t rng_a;
static float rng(void)
{
    rng_a += 0x6d2b79f5u;
    uint32_t t = (rng_a ^ (rng_a >> 15)) * (1u | rng_a);
    t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
    return (float)((double)(t ^ (t >> 14)) / 4294967296.0);
}

static void init_tables(void)
{
    static bool done;
    if (done) return;
    done = true;
    for (int i = 0; i < KOBI_SAMPLES; i++) { float a = (float)i / KOBI_SAMPLES * TAU; COSV[i] = cosf(a); SINV[i] = sinf(a); }
    rng_a = 0x5eed;
    float t = 1.4f;
    while (t < 900 && N_BLINKS < 510) {
        BLINKS[N_BLINKS++] = t;
        t += 1.9f + rng() * 2.7f;
        if (rng() < .18f) { BLINKS[N_BLINKS++] = t; t += .24f; }
    }
}

static float loop_noise(float t, float period, float seed)
{
    float p = t / period * TAU;
    return .55f * sinf(p + seed) + .3f * sinf(2 * p + seed * 1.7f + 1.1f) + .15f * sinf(3 * p + seed * 2.3f + 2.4f);
}

/* Rebase on the blink cycle. The eight unrelated oscillators keep their phases. */
void kobi_rebase(kobi_engine_t *e)
{
    static const float period[]={11.3f,3.7f,9.1f,4.3f,13.7f,7.9f,5.3f,3.4f};
    for (int i=0;i<8;i++) e->phase[i]=fmodf(e->phase[i]+898.f,period[i]);
    e->blink_at=fmaxf(-10.f,e->blink_at-898.f);
    e->look_at=fmaxf(-10.f,e->look_at-898.f);
    e->expr_at=fmaxf(-10.f,e->expr_at-898.f);
    e->shape_at=fmaxf(-10.f,e->shape_at-898.f);
}
static float blink_lid(float t)
{
    /* 原引擎眨眼表只覆盖约 900 秒；设备长期运行，这里按 898 秒循环 */
    t = fmodf(t, 898.f);
    int lo = 0, hi = N_BLINKS;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (BLINKS[mid] <= t) lo = mid + 1;
        else hi = mid;
    }
    if (lo) {
        float k = (t - BLINKS[lo - 1]) / BLINK_DUR;
        if (k <= 1) return k < .45f ? 1 - k / .45f : (k - .45f) / .55f;
    }
    return 1;
}

int kobi_expr_index(const char *id)
{
    for (int i = 0; i < KOBI_EXPR_N; i++) if (!strcmp(KOBI_EXPR_IDS[i], id)) return i;
    return -1;
}

void kobi_engine_init(kobi_engine_t *e, int shape, int expr)
{
    init_tables();
    memset(e, 0, sizeof(*e));
    if ((unsigned)shape >= KOBI_SHAPE_N) shape = 0;
    if ((unsigned)expr >= KOBI_EXPR_N) expr = 0;
    e->shape = shape; e->shape_prev = -1; e->shape_at = -10;
    e->expr = KOBI_EXPRS[expr]; e->expr_id = expr; e->expr_prev_id = -2; e->expr_at = -10;
    kobi_look_t none = {0, 0, 0, 0, 1};
    e->look = none; e->look_prev = none; e->look_at = -10; e->look_morph = .24f;
    e->blink_at = -10;
}

void kobi_engine_set_shape(kobi_engine_t *e, int shape, float now)
{
    if ((unsigned)shape >= KOBI_SHAPE_N || shape == e->shape) return;
    float t = kobi_engine_shape_mix(e, now);
    for (int i = 0; i < KOBI_SHAPE_N; ++i) e->source_weight[i] *= 1.f - t;
    e->source_weight[e->shape] += t;
    e->shape_prev = e->shape; e->shape = shape; e->shape_at = now;
}

static void blend_expr(const kobi_expr_t *a, const kobi_expr_t *b, float t, kobi_expr_t *o)
{
    o->gaze.yaw = lerpf(a->gaze.yaw, b->gaze.yaw, t);
    o->gaze.pitch = lerpf(a->gaze.pitch, b->gaze.pitch, t);
    o->gaze.roll = lerpf(a->gaze.roll, b->gaze.roll, t);
    o->split = lerpf(a->split, b->split, t);
    for (int i = 0; i < 2; i++) {
        o->eyes[i].w = lerpf(a->eyes[i].w, b->eyes[i].w, t);
        o->eyes[i].h = lerpf(a->eyes[i].h, b->eyes[i].h, t);
        o->eyes[i].tilt = lerpf(a->eyes[i].tilt, b->eyes[i].tilt, t);
        o->eyes[i].open = lerpf(a->eyes[i].open, b->eyes[i].open, t);
    }
}

void kobi_engine_expr_now(kobi_engine_t *e, float now, kobi_expr_t *out)
{
    if (e->expr_prev_id == -2) { *out = e->expr; return; }
    float k = (now - e->expr_at) / .45f;
    if (k >= 1) { *out = e->expr; return; }
    blend_expr(&e->expr_prev, &e->expr, ease_out_quint(clampf(k, 0, 1)), out);
}

static void eye_offset(const kobi_engine_t *e, int shape, float now, float *out)
{
    const float *to = KOBI_EYE_OFF[shape][e->expr_id + 1];
    float t = ease_out_quint(clampf((now - e->expr_at) / .45f, 0.f, 1.f));
    for (int j = 0; j < 2; ++j)
        out[j] = t >= 1.f ? to[j] : lerpf(e->eye_source[shape][j], to[j], t);
}

void kobi_engine_set_expr(kobi_engine_t *e, const kobi_expr_t *x, int id, float now)
{
    if (id >= 0 && id == e->expr_id) return;   /* 同一对象不重复设置（与 JS 引用比较一致） */
    if (!x || id < -1 || id >= KOBI_EXPR_N) return;
    /* A second touch can interrupt the 450 ms transition. Keep the displayed pose. */
    kobi_expr_t current;
    kobi_engine_expr_now(e, now, &current);
    for (int i = 0; i < KOBI_SHAPE_N; ++i) eye_offset(e, i, now, e->eye_source[i]);
    e->expr_prev = current; e->expr_prev_id = e->expr_id;
    e->expr = *x; e->expr_id = id; e->expr_at = now;
}

static void look_now(kobi_engine_t *e, float now, kobi_look_t *o)
{
    if (!(e->look_morph > 0)) { *o = e->look; return; }
    float k = (now - e->look_at) / e->look_morph;
    if (k >= 1) { *o = e->look; return; }
    float t = ease_out_quint(clampf(k, 0, 1));
    o->yaw = lerpf(e->look_prev.yaw, e->look.yaw, t);
    o->pitch = lerpf(e->look_prev.pitch, e->look.pitch, t);
    o->mix = lerpf(e->look_prev.mix, e->look.mix, t);
    o->spin = lerpf(e->look_prev.spin, e->look.spin, t);
    o->wander = lerpf(e->look_prev.wander, e->look.wander, t);
}

void kobi_engine_set_look(kobi_engine_t *e, const kobi_look_t *look, float now, float morph)
{
    kobi_look_t cur; look_now(e, now, &cur);
    e->look_prev = cur;
    if (look) e->look = *look; else { kobi_look_t n = {0, 0, 0, 0, 1}; e->look = n; }
    e->look_at = now; e->look_morph = morph;
}

float kobi_engine_shape_mix(const kobi_engine_t *e, float now)
{
    return e->shape_prev < 0 ? 1.f : ease_out_quint(clampf((now - e->shape_at) / .45f, 0.f, 1.f));
}
static void shape_now(kobi_engine_t *e, float now, float *out)
{
    const float *to = KOBI_SHAPE_RADII[e->shape];
    float t = kobi_engine_shape_mix(e, now);
    if (t >= 1.f) memcpy(out, to, sizeof(float) * 64);
    else {
        memset(out, 0, sizeof(float) * KOBI_SAMPLES);
        for (int j = 0; j < KOBI_SHAPE_N; ++j) {
            float weight = e->source_weight[j];
            if (weight == 0) continue;
            for (int i = 0; i < KOBI_SAMPLES; ++i) out[i] += weight * KOBI_SHAPE_RADII[j][i];
        }
        for (int i = 0; i < KOBI_SAMPLES; ++i) out[i] = lerpf(out[i], to[i], t);
    }
    if (e->deform) e->deform(e->deform_ud, out);
}

static void decalage(kobi_engine_t *e, float now, float *o)
{
    eye_offset(e, e->shape, now, o);
    float t = kobi_engine_shape_mix(e, now);
    if (t >= 1.f) return;
    float from[2] = {0};
    for (int i = 0; i < KOBI_SHAPE_N; ++i) {
        float weight = e->source_weight[i], xy[2];
        if (weight == 0) continue;
        eye_offset(e, i, now, xy);
        from[0] += xy[0] * weight;
        from[1] += xy[1] * weight;
    }
    o[0] = lerpf(from[0], o[0], t);
    o[1] = lerpf(from[1], o[1], t);
}

static float radius_at(const float *radii, float angle)
{
    float t = fmodf(fmodf(angle / TAU, 1.f) + 1.f, 1.f) * 64;
    int i = (int)floorf(t);
    return lerpf(radii[i % 64], radii[(i + 1) % 64], t - i);
}

static void spin3(const float *u, const float *v, float ang, float *ou, float *ov)
{
    float c = cosf(ang), s = sinf(ang), tu[3], tv[3];
    for (int i = 0; i < 3; i++) { tu[i] = u[i] * c + v[i] * s; tv[i] = v[i] * c - u[i] * s; }
    memcpy(ou, tu, sizeof tu); memcpy(ov, tv, sizeof tv);
}

void kobi_engine_sample(kobi_engine_t *e, float now, kobi_frame_t *out)
{
    const float R = 100.f;
    float radii[64];
    shape_now(e, now, radii);
    kobi_expr_t ex; kobi_engine_expr_now(e, now, &ex);
    float dec[2]; decalage(e, now, dec);
    kobi_look_t lk; look_now(e, now, &lk);
    /* liveliness */
    float wander = lk.wander;
    float dYaw = (loop_noise(now+e->phase[0], 11.3f, .4f) * 5.5f + loop_noise(now+e->phase[1], 3.7f, 2.1f) * 1.6f) * wander;
    float dPitch = (loop_noise(now+e->phase[2], 9.1f, 1.3f) * 4.2f + loop_noise(now+e->phase[3], 4.3f, .7f) * 1.3f) * wander;
    float dRoll = loop_noise(now+e->phase[4], 13.7f, 3.2f) * 2.2f * wander;
    float lid = blink_lid(now);
    float driftX = loop_noise(now+e->phase[5], 7.9f, 1.9f) * .006f, driftY = loop_noise(now+e->phase[6], 5.3f, .3f) * .007f;
    float breath = 1 + sinf((now+e->phase[7]) / 3.4f * TAU) * .005f;
    kobi_gaze_t g = { lerpf(ex.gaze.yaw, lk.yaw, lk.mix) + dYaw - lk.spin, lerpf(ex.gaze.pitch, lk.pitch, lk.mix) + dPitch, ex.gaze.roll + dRoll };
    float forced = clampf((now - e->blink_at) / .2f, 0, 1);
    float forced_lid = forced < 1 ? fabsf(forced * 2 - 1) : 1;
    if (forced_lid < lid) lid = forced_lid;
    float offX = driftX, offY = driftY;
    for (int i = 0; i < 64; i++) {
        float r = radii[i];
        out->body[2 * i] = (r * COSV[i] + offX) * R;
        out->body[2 * i + 1] = (r * SINV[i] * breath + offY) * R;
    }
    /* 眼睛 */
    float f[3] = {0, 0, 1}, right[3] = {1, 0, 0}, down[3] = {0, 1, 0};
    spin3(f, right, deg(g.yaw), f, right);
    spin3(down, f, deg(g.pitch), down, f);
    spin3(right, down, deg(g.roll), right, down);
    out->n_eyes = 0;
    for (int i = 0; i < 2; i++) {
        float side = i == 0 ? -1.f : 1.f, ef[3], er[3];
        spin3(f, right, deg(ex.split * side), ef, er);
        float ex_ = ef[0] * R, ey_ = ef[1] * R, depth = ef[2];
        float a = er[0], b = er[1], c = down[0], d = down[1];
        if (depth <= .02f) continue;
        const kobi_eye_t *cfg = &ex.eyes[i];
        float fit = radius_at(radii, atan2f(ey_, ex_));
        float phi = deg(cfg->tilt), cp = cosf(phi), sp = sinf(phi);
        float ax = a * cp + c * sp, ay = b * cp + d * sp, cx2 = -a * sp + c * cp, cy2 = -b * sp + d * cp;
        float lidv = lid < cfg->open ? lid : cfg->open;
        float k = .06f + .94f * clampf(lidv, 0, 1);
        int n = out->n_eyes++;
        out->eyes[n].m[0] = ax; out->eyes[n].m[1] = ay * k; out->eyes[n].m[2] = cx2; out->eyes[n].m[3] = cy2 * k;
        out->eyes[n].m[4] = ex_ * fit + (offX + dec[0]) * R;
        out->eyes[n].m[5] = ey_ * fit + (offY + dec[1]) * R;
        out->eyes[n].w = cfg->w * R; out->eyes[n].h = cfg->h * R;
        out->eyes[n].alpha = clampf(depth / .12f, 0, 1);
    }
    (void)REST_GAZE; (void)EYE_SPLIT;
}
