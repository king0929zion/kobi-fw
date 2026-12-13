#include "kmaze.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

static void clear_ball(const km_game *g)
{
    assert(isfinite(g->x) && isfinite(g->y));
    for (int y = 0; y < KM_ROWS; ++y) for (int x = 0; x < KM_COLS; ++x) {
        if (km_cell(g->level,x,y) != '#') continue;
        float dx = fmaxf(0,fmaxf(x-g->x,g->x-(x+1)));
        float dy = fmaxf(0,fmaxf(y-g->y,g->y-(y+1)));
        assert(dx*dx+dy*dy >= KM_BALL_R*KM_BALL_R-.00001f);
    }
}

static int test_solve(unsigned level, int *turns)
{
    km_game g;
    km_start(&g, level);
    enum { NC = KM_COLS*KM_ROWS };
    int seen[NC], q[NC], path[NC], head = 0, len = 1, steps = 0, starts = 0, goals = 0;
    unsigned mask = 0;
    for (int i = 0; i < NC; ++i) {
        seen[i] = -1;
        char c = km_cell(level, i%KM_COLS, i/KM_COLS);
        starts += c == 'S'; goals += c == 'G';
        if (!(i%KM_COLS) || i%KM_COLS==KM_COLS-1 || i/KM_COLS==0 || i/KM_COLS==KM_ROWS-1) assert(c == '#');
        if (c != '#') ++mask;
    }
    assert(starts == 1 && goals == 1);
    int start = (int)g.y * KM_COLS + (int)g.x, goal = (int)g.gy * KM_COLS + (int)g.gx;
    seen[start] = start; q[0] = start;
    while (head < len) {
        int p = q[head++], d[] = {1,-1,KM_COLS,-KM_COLS};
        for (int j = 0; j < 4; ++j) {
            int n = p + d[j];
            if (km_cell(level,n%KM_COLS,n/KM_COLS)=='#' || seen[n]>=0) continue;
            seen[n] = p; q[len++] = n;
        }
    }
    assert((unsigned)len == mask && seen[goal] >= 0);
    for (int p = goal; p != start; p = seen[p]) path[steps++] = p;
    int last = 0;
    *turns = 0;
    for (int i = steps-1; i >= 0; --i) {
        int dir = path[i] - (i == steps-1 ? start : path[i+1]);
        *turns += last != 0 && last != dir;
        last = dir;
        float tx = path[i]%KM_COLS + .5f, ty = path[i]/KM_COLS + .5f;
        for (int j = 0; j < 260 && !g.won; ++j) {
            float dx = tx-g.x, dy = ty-g.y;
            if (fabsf(dx)+fabsf(dy) < .028f) break;
            km_step(&g, .9f*dx-.15f*g.vx, .9f*dy-.15f*g.vy, 8);
            clear_ball(&g);
        }
        assert(g.won || (fabsf(tx-g.x)+fabsf(ty-g.y)<.03f));
        km_stop(&g);
    }
    assert(g.won);
    float x = g.x, y = g.y;
    km_step(&g, -.65f, -.65f, 6000);
    assert(g.x==x && g.y==y);
    km_start(&g,level);
    assert(!g.won && (int)g.x==start%KM_COLS);
    for (int i = 0; i < 250; ++i) km_step(&g,.018f,-.023f,25);
    assert(g.x == (start%KM_COLS)+.5f && g.y == (start/KM_COLS)+.5f);
    for (unsigned i = 0, seed=3517; i < 2200; ++i) {
        seed = seed*1664525u + 1013904223u;
        float a = ((int)(seed%201)-100)/75.f;
        seed = seed*1664525u + 1013904223u;
        float b = ((int)(seed%201)-100)/75.f;
        km_step(&g, a, b, i%17 ? 25 : 30000);
        clear_ball(&g);
    }
    printf("Level %u: %d solution steps, %d turns, no wall penetration\n", level+1, steps, *turns);
    return steps;
}
static unsigned layout_hash(unsigned level)
{
    uint32_t h = 2166136261u;
    for (int y = 0; y < KM_ROWS; ++y)
        for (int x = 0; x < KM_COLS; ++x)
            h = (h ^ (unsigned)km_cell(level, x, y)) * 16777619u;
    return h;
}

static void test_unique_layouts(void)
{
    for (unsigned a = 0; a < KM_LEVELS; ++a)
        for (unsigned b = a + 1; b < KM_LEVELS; ++b)
            for (int reflect = 0; reflect < 4; ++reflect) {
                unsigned diff = 0;
                for (int y = 1; y < KM_ROWS-1; ++y)
                    for (int x = 1; x < KM_COLS-1; ++x)
                        diff += (km_cell(a,x,y)=='#') !=
                                (km_cell(b,reflect&1 ? KM_COLS-1-x : x,
                                           reflect&2 ? KM_ROWS-1-y : y)=='#');
                assert(diff >= 10);  /* No copy or simple mirror with moved goals. */
            }
}

static float speed_at(float tilt)
{
    km_game g = {.x=7.42f,.y=7.5f,.gx=-4,.gy=-4,.level=0};
    for (unsigned i=0; i<120; ++i) { km_step(&g,tilt,0,8); clear_ball(&g); }
    assert(g.y==7.5f && g.x>8.5f && g.x<13.72f);
    return g.vx;
}

static void test_tuning(void)
{
    float moderate = speed_at(.25f), firm = speed_at(.45f);
    /* Compared with the old measured speeds at 960 ms of 3.18 / 5.72 cells/s. */
    assert(moderate > 3.86f && moderate < 4.0f);
    assert(firm > 6.99f && firm < 7.15f);
    printf("Tilt 0.25g / 0.45g: %.2f / %.2f cells/s\n", moderate, firm);

    km_game wall;
    km_start(&wall,0);
    wall.x=3.6f; wall.vx=7.8f; wall.ax=.65f;
    km_step(&wall,.65f,0,30000);
    clear_ball(&wall);
    assert(wall.x>3.71f && wall.x<3.721f && wall.vx==0.f);
    km_game corner;
    km_start(&corner,0);
    corner.x=3.32f; corner.y=1.6f; corner.vx=7.8f; corner.vy=7.8f;
    corner.ax=corner.ay=.65f;
    for (unsigned i=0; i<100; ++i) {
        km_step(&corner,.65f,.65f, i % 3 ? 6 : 30000);
        clear_ball(&corner);
        assert(corner.y<=7.721f);
        if (corner.y < 7.f) assert(corner.x<=3.721f);
    }
}
int main(void)
{
    km_cal c;
    km_vec f = {0,0,1}, r = {0,.44f,.898f}, d = {-.52f,0,.854f};
    assert(km_calibrate(&c,f,r,d));
    float x,y;
    km_project(&c,f,&x,&y); assert(fabsf(x)+fabsf(y)<.001f);
    km_project(&c,r,&x,&y); assert(x>.43f && fabsf(y)<.01f);
    km_project(&c,d,&x,&y); assert(y>.51f && fabsf(x)<.01f);
    assert(!km_calibrate(&c,f,f,d) && !km_calibrate(&c,f,r,r));
    assert(!km_pose_ok((km_vec){NAN,0,1}) && !km_pose_ok((km_vec){0,0,0}));
    assert(km_calibrate(&c,f,(km_vec){0,-.44f,.898f},(km_vec){.52f,0,.854f}));
    km_project(&c,(km_vec){0,-.44f,.898f},&x,&y);
    assert(x>.43f && fabsf(y)<.01f);
    test_tuning();
    test_unique_layouts();
    assert(layout_hash(0)==0xd2cd2c05u && layout_hash(1)==0x4ef4fc99u && layout_hash(2)==0xd4f47a3du);
    int last = 0, last_turns = 0;
    for (unsigned i=0;i<KM_LEVELS;++i) {
        int turns, n = test_solve(i, &turns);
        assert(n > last);
        assert(turns > last_turns);
        last = n; last_turns = turns;
    }
    puts("MAZE HOST PASS");
}
