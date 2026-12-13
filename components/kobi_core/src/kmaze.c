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

void km_stop(km_game *g) { g->vx = g->vy = g->ax = g->ay = g->impact = 0; }

static float clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float square(float x) { return x * x; }

#define MAX_SPEED 8.25f
#define MAX_TILT .65f
#define DEAD_TILT .035f
#define ROLL_RESIST 1.15f
#define LINEAR_DRAG 2.65f
#define GRAVITY_GAME 56.f
#define CONTACT_PAD .00010f

typedef struct { float nx, ny, depth; } contact_t;

/* The closest point on a solid cell gives a real circle-vs-wall contact.
 * Pick the deepest (nearest) surface, so a tiled straight wall stays straight
 * at cell seams. Only the cells around the marble's bounding box are visited. */
static bool wall_contact(const km_game *g, float x, float y, contact_t *h)
{
    const float r = KM_BALL_R;
    float best = r*r, nx = 0, ny = 0;
    for (int j = (int)floorf(y-r); j <= (int)floorf(y+r); ++j)
        for (int i = (int)floorf(x-r); i <= (int)floorf(x+r); ++i) {
            if (km_cell(g->level, i, j) != '#') continue;
            float dx = x-clamp(x, i, i+1), dy = y-clamp(y, j, j+1);
            float d2 = dx*dx + dy*dy;
            if (d2 >= best) continue;
            if (d2 < 1e-12f) {
                /* Recovery for a deeply overlapping start (never produced by valid
                 * substeps); choose the closest tile face, not an arbitrary axis. */
                float l=x-i, rr=i+1-x, t=y-j, b=j+1-y;
                float m = fminf(fminf(l,rr),fminf(t,b));
                if (m == l) *h=(contact_t){-1,0,r+l};
                else if (m == rr) *h=(contact_t){1,0,r+rr};
                else if (m == t) *h=(contact_t){0,-1,r+t};
                else *h=(contact_t){0,1,r+b};
                return true;
            }
            best=d2; nx=dx; ny=dy;
        }
    if (best == r*r) return false;
    float d=sqrtf(best);
    *h = (contact_t){nx/d,ny/d,r-d};
    return true;
}

static void advance_ball(km_game *g, float dt)
{
    float x = g->x + g->vx*dt, y = g->y + g->vy*dt;
    contact_t h;
    for (unsigned pass=0; pass<4; ++pass) {
        if (!wall_contact(g,x,y,&h)) { g->x=x; g->y=y; return; }
        float v = g->vx*h.nx + g->vy*h.ny;
        if (v < 0) {
            float speed = -v;
            if (speed > g->impact) g->impact = speed;
            /* Real marble gives a short normal rebound at high speed. A
             * slow contact has no bounce, and in either case tangent stays. */
            float restitution = speed > 1.6f ? .19f : 0.f;
            float impulse = (1.f+restitution)*speed;
            g->vx += h.nx*impulse;
            g->vy += h.ny*impulse;
        }
        x += h.nx*(h.depth+CONTACT_PAD);
        y += h.ny*(h.depth+CONTACT_PAD);
    }
    /* A pathological simultaneous contact cannot move into solid geometry. */
    if (!wall_contact(g,x,y,&h)) { g->x=x; g->y=y; }
}

void km_step(km_game *g, float x, float y, unsigned ms)
{
    if (g->won || !isfinite(x) || !isfinite(y)) return;
    g->impact = 0.f;
    if (ms > 60) ms = 60;  /* No jump or timer catch-up after a stalled frame. */
    float tt = x*x+y*y;
    if (tt > MAX_TILT*MAX_TILT) {
        float k = MAX_TILT/sqrtf(tt);
        x*=k; y*=k;
    }
    for (; ms && !g->won;) {
        /* Combined displacement is under .050 cell even at the cap. This
         * is far less than the ball radius and width of every wall. */
        unsigned n = ms > 6 ? 6 : ms;
        ms -= n;
        float dt=n*.001f, filter=dt/(.044f+dt);
        g->ax += (x-g->ax)*filter;
        g->ay += (y-g->ay)*filter;
        float a2=g->ax*g->ax+g->ay*g->ay;
        float drive = a2 > DEAD_TILT*DEAD_TILT ? GRAVITY_GAME*(1.f-DEAD_TILT/sqrtf(a2)) : 0.f;
        float drag=1.f-dt*LINEAR_DRAG;
        float vx=g->vx*drag+g->ax*drive*dt, vy=g->vy*drag+g->ay*drive*dt;
        float v2=vx*vx+vy*vy;
        float rolling=ROLL_RESIST*dt;
        if (v2 <= rolling*rolling) g->vx=g->vy=0.f;
        else {
            float v=sqrtf(v2);
            float k=fminf(v-rolling,MAX_SPEED)/v;
            g->vx=vx*k; g->vy=vy*k;
        }
        if (g->vx != 0.f || g->vy != 0.f) advance_ball(g,dt);
        if (square(g->x-g->gx)+square(g->y-g->gy) < .43f*.43f) {
            g->won=true;
            km_stop(g);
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
    *c = (km_cal){normal, r, d};
    return true;
}

void km_project(const km_cal *c, km_vec v, float *x, float *y)
{
    float len2 = dot(v, v);
    if (!(len2 >= .77f*.77f && len2 <= 1.2f*1.2f)) { *x=*y=0; return; }
    /* A unit gravity vector projected on the playfield gives sin(tilt).
     * Normalize variation in accelerometer magnitude; no atan/trig needed. */
    km_vec a = sub(scale(v,1.f/sqrtf(len2)), c->flat);
    *x = dot(a,c->right);
    *y = dot(a,c->down);
}
