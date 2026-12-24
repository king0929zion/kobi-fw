/* Kobi 角色引擎：kobi-pin.html bloub 引擎（BotEngine）idle 状态的 C 移植。
 * 轮廓采样 64 点、Catmull-Rom 闭合路径、眼睛 3D 视线、眼睛避让偏移（离线预计算表）、
 * 眨眼时间表（含约 18% 双眨）、表情插值、liveliness 呼吸与漂移，都与原引擎一致。 */
#pragma once
#include <stdbool.h>

#define KOBI_SHAPE_N 8
#define KOBI_EXPR_N 17
#define KOBI_SAMPLES 64

typedef struct { float yaw, pitch, roll; } kobi_gaze_t;
typedef struct { float w, h, tilt, open; } kobi_eye_t;
typedef struct { kobi_gaze_t gaze; float split; kobi_eye_t eyes[2]; } kobi_expr_t;
typedef struct { float yaw, pitch, mix, spin, wander; } kobi_look_t;

extern const char *const KOBI_SHAPE_IDS[KOBI_SHAPE_N];
extern const float KOBI_SHAPE_RADII[KOBI_SHAPE_N][64];
extern const char *const KOBI_EXPR_IDS[KOBI_EXPR_N];
extern const kobi_expr_t KOBI_EXPRS[KOBI_EXPR_N];
extern const float KOBI_EYE_OFF[KOBI_SHAPE_N][KOBI_EXPR_N + 1][2];

typedef void (*kobi_deform_fn)(void *ud, float *radii);

typedef struct {
    int shape, shape_prev;      /* -1 = 无 */
    float shape_at;
    /* Source pose at the last interruption. Shapes share weights with stickers. */
    float source_weight[KOBI_SHAPE_N];
    float eye_source[KOBI_SHAPE_N][2];
    kobi_expr_t expr, expr_prev;
    int expr_id, expr_prev_id;  /* 表中下标，-1 表示自定义（如长按眯眼），-2 表示无 */
    float expr_at;
    kobi_look_t look, look_prev;
    float look_at, look_morph;
    float blink_at;
    float phase[8];
    kobi_deform_fn deform; void *deform_ud;
} kobi_engine_t;

/* 一帧输出（引擎单位，R=100，原点为中心） */
typedef struct {
    float body[KOBI_SAMPLES * 2];   /* 64 个轮廓点（未展平） */
    int   n_eyes;
    struct { float m[6]; float w, h, alpha; } eyes[2];   /* m = SVG matrix(a,b,c,d,e,f) */
} kobi_frame_t;

void kobi_rebase(kobi_engine_t *e);
int  kobi_expr_index(const char *id);
void kobi_engine_init(kobi_engine_t *e, int shape, int expr);
void kobi_engine_set_shape(kobi_engine_t *e, int shape, float now);
float kobi_engine_shape_mix(const kobi_engine_t *e, float now);
void kobi_engine_set_expr(kobi_engine_t *e, const kobi_expr_t *x, int id, float now);
void kobi_engine_set_look(kobi_engine_t *e, const kobi_look_t *look /* NULL = 不看 */, float now, float morph);
void kobi_engine_sample(kobi_engine_t *e, float now, kobi_frame_t *out);
/* 当前（插值后的）表情，用于计算相对视线 */
void kobi_engine_expr_now(kobi_engine_t *e, float now, kobi_expr_t *out);
