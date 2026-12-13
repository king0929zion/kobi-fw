#include "kmaze.h"
#include <math.h>

static const char MAP[KM_LEVELS][KM_ROWS][KM_COLS + 1] = {
    {"###############", "#S..#....G....#", "###.#.#.#####.#",
     "#.#.#.#.#.....#", "#.#.###.#.#####", "#.#.#...#.....#",
     "#.#.#.#######.#", "#.....#.......#", "###############"},
    {"###############", "#S..#.....#...#", "###.#.#.###.#.#",
     "#.#.#.#..G..#.#", "#.#.#########.#", "#...#.........#",
     "#.###.#######.#", "#.....#.......#", "###############"},
    {"###############", "#S#...#.......#", "#.#.#.###.###.#",
     "#...#.....#...#", "###########.###", "#........G#...#",
     "#.#.#########.#", "#.#...........#", "###############"},
    /* After the original three, add false turns, then more consecutive switchbacks.
     * Shortest routes (cells / turns): 49/16, 50/17, 51/18, 52/19, 53/21, 54/22. */
    {"###############", "#.........#...#", "#.#######.#.#.#",
     "#.#.....#...#.#", "#.#.###..####.#", "#...#...#.....#",
     "####..###..##.#", "#S....#.G.#...#", "###############"},
    {"###############", "#.......#....S#", "#.#####.#.#####",
     "#.....#.#.....#", "####..#.##.##.#", "#...#.#...#...#",
     "#.#.#..##.#.#.#", "#G#...#.....#.#", "###############"},
    {"###############", "#G....#.......#", "#####.#.#####.#",
     "#...#...#...#.#", "#.#.##.##.#.#.#", "#.#...#...#.#.#",
     "#..##.#.###.#.#", "#.S.#...#.....#", "###############"},
    {"###############", "#.G.#...#.....#", "#.###.#.#.###.#",
     "#.#...#...#...#", "#.#.##.#.##.###", "#.#.....#...#.#",
     "#..####.#.###S#", "#.......#.....#", "###############"},
    {"###############", "#..S#...#.....#", "#.##..#.#.###.#",
     "#...#.#...#...#", "###.#G.###..###", "#...#.#...#...#",
     "#.##.#..#.###.#", "#.......#.....#", "###############"},
    {"###############", "#...#...#S#...#", "#.#.#.#.#.#.#.#",
     "#.#...#...#.#G#", "#..#######...##", "#.#...#...#...#",
     "#.#.#.#.#.###.#", "#...#...#.....#", "###############"},
};

char km_cell(unsigned l, int x, int y)
{
    if (l >= KM_LEVELS || (unsigned)x >= KM_COLS || (unsigned)y >= KM_ROWS) return '#';
    return MAP[l][y][x];
}

void km_start(km_game *g, unsigned l)
{
    *g = (km_game){.level = l < KM_LEVELS ? l : 0};
    for (int y = 0; y < KM_ROWS; ++y) for (int x = 0; x < KM_COLS; ++x) {
        char c = km_cell(g->level, x, y);
        if (c == 'S') { g->x = x + .5f; g->y = y + .5f; }
        if (c == 'G') { g->gx = x + .5f; g->gy = y + .5f; }
    }
}

void km_stop(km_game *g) { g->vx = g->vy = g->ax = g->ay = 0; }

static float clamp(float v, float lo, float hi) { return fminf(hi, fmaxf(lo, v)); }
static float square(float x) { return x * x; }
static bool hits(const km_game *g, float x, float y)
{
    const float r = KM_BALL_R;
    for (int j = (int)floorf(y - r); j <= (int)floorf(y + r); ++j)
        for (int i = (int)floorf(x - r); i <= (int)floorf(x + r); ++i)
            if (km_cell(g->level, i, j) == '#' &&
                square(x - clamp(x, i, i + 1)) + square(y - clamp(y, j, j + 1)) < r * r)
                return true;
    return false;
}

static void slide(km_game *g, float *pos, float *vel, bool along_x, float dt)
{
    float to = *pos + *vel * dt;
    if (!hits(g, along_x ? to : g->x, along_x ? g->y : to)) { *pos = to; return; }
    float lo = *pos, hi = to;
    for (unsigned i = 0; i < 9; ++i) {
        float m = (lo + hi) * .5f;
        if (hits(g, along_x ? m : g->x, along_x ? g->y : m)) hi = m;
        else lo = m;
    }
    *pos = lo;
    *vel = 0;
}

void km_step(km_game *g, float x, float y, unsigned ms)
{
    if (g->won || !isfinite(x) || !isfinite(y)) return;
    if (ms > 60) ms = 60;  /* No jump or timer catch-up after a stalled frame. */
    x = fabsf(x) < .035f ? 0 : clamp(x, -.65f, .65f);
    y = fabsf(y) < .035f ? 0 : clamp(y, -.65f, .65f);
    for (; ms && !g->won;) {
        /* At the 7.8 cell/s cap each axis moves < .047 cells per step. */
        unsigned n = ms > 6 ? 6 : ms;
        ms -= n;
        float dt = n * .001f;
        float f = dt / (.048f + dt), decay = 1.f - dt * 3.2f;
        g->ax += (x - g->ax) * f; g->ay += (y - g->ay) * f;
        g->vx = clamp(g->vx * decay + 53.f * g->ax * dt, -7.8f, 7.8f);
        g->vy = clamp(g->vy * decay + 53.f * g->ay * dt, -7.8f, 7.8f);
        slide(g, &g->x, &g->vx, true, dt);
        slide(g, &g->y, &g->vy, false, dt);
        if (square(g->x - g->gx) + square(g->y - g->gy) < .43f * .43f) {
            g->won = true; km_stop(g);
        }
    }
}

static float dot(km_vec u, km_vec v) { return u.x * v.x + u.y * v.y + u.z * v.z; }
static km_vec sub(km_vec u, km_vec v) { return (km_vec){u.x-v.x,u.y-v.y,u.z-v.z}; }
static km_vec scale(km_vec u, float a) { return (km_vec){u.x*a,u.y*a,u.z*a}; }

bool km_pose_ok(km_vec v)
{
    float s = dot(v, v);
    return s >= .77f*.77f && s <= 1.2f*1.2f;
}

bool km_calibrate(km_cal *c, km_vec flat, km_vec right, km_vec down)
{
    if (!km_pose_ok(flat) || !km_pose_ok(right) || !km_pose_ok(down)) return false;
    km_vec normal = scale(flat, 1.f / sqrtf(dot(flat, flat)));
    km_vec r = sub(right, scale(normal, dot(right, normal)));
    km_vec d = sub(down, scale(normal, dot(down, normal)));
    float mr = sqrtf(dot(r, r)), md = sqrtf(dot(d, d));
    if (mr < .20f || md < .20f || mr > .85f || md > .85f ||
        dot(normal, right) < .48f || dot(normal, down) < .48f) return false;
    r = scale(r, 1.f / mr); d = scale(d, 1.f / md);
    float e = dot(r, d);
    if (fabsf(e) > .38f) return false;
    d = scale(sub(d, scale(r, e)), 1.f / sqrtf(1.f - e*e));
    *c = (km_cal){flat, r, d};
    return true;
}

void km_project(const km_cal *c, km_vec v, float *x, float *y)
{
    km_vec a = sub(v, c->flat);
    *x = dot(a, c->right);
    *y = dot(a, c->down);
}
