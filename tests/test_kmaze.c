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

static km_game test_ball(float x, float y)
{
    return (km_game){.x=x,.y=y,.gx=-4,.gy=-4,.level=0};
}

static void test_tuning(void)
{
    float moderate = speed_at(.25f), firm = speed_at(.45f);
    /* r4.3.9: 3.92 and 7.05 at 960 ms. More control at small tilt, without slowing hard tilts. */
    assert(moderate > 3.67f && moderate < 3.80f);
    assert(firm > 7.52f && firm < 7.68f);
    printf("Tilt 0.25g / 0.45g: %.2f / %.2f cells/s\n", moderate, firm);

    km_game wall = test_ball(3.6f,1.5f);
    wall.vx=7.8f; wall.ax=.65f;
    km_step(&wall,.65f,0,18);
    clear_ball(&wall);
    assert(wall.x>3.718f && wall.x<=3.72f && wall.vx < -1.4f && wall.vx > -1.7f && wall.impact > 7.6f);
    printf("Hard head-on wall: rebound %.2f cells/s (previous 0.00)\n",wall.vx);
    for (unsigned i=0; i<280; ++i) { km_step(&wall,.65f,0,60000); clear_ball(&wall); }
    assert(wall.x > 3.718f && wall.x <= 3.72f && fabsf(wall.vx) < .01f);

    km_game gentle=test_ball(3.7188f,1.5f);
    gentle.vx=.34f;
    km_step(&gentle,0,0,6);
    clear_ball(&gentle);
    assert(gentle.vx==0.f && gentle.x<3.72f && gentle.impact < .35f);

    km_game corner = test_ball(3.25f,1.7f);
    corner.vx=-3.f; corner.vy=5.5f;
    for (unsigned i=0; i<10; ++i) { km_step(&corner,-.32f,.33f,12); clear_ball(&corner); }
    assert(corner.x>3.28f && corner.y>1.87f && corner.vy>1.2f);
    printf("Convex corner: %.2f cells/s down the bend after 120 ms (previous 0.00, stuck)\n",corner.vy);

    km_game seam=test_ball(7.4f,7.7198f);
    for (unsigned i=0; i<60; ++i) { km_step(&seam,.36f,.36f,8); clear_ball(&seam); }
    assert(seam.x>8.54f && seam.vx>4.4f && seam.y>7.718f && fabsf(seam.vy)<.08f);

    km_game axis=test_ball(8.8f,7.5f), diagonal=axis;
    for (unsigned i=0; i<26; ++i) {
        km_step(&axis,.44f,0,6); km_step(&diagonal,.44f*.70710678f,.44f*.70710678f,6);
        clear_ball(&axis); clear_ball(&diagonal);
    }
    assert(fabsf(hypotf(diagonal.vx,diagonal.vy)-axis.vx)<.0001f);
    diagonal=test_ball(8.8f,7.5f); diagonal.vx=diagonal.vy=7.8f;
    km_step(&diagonal,.65f,.65f,6); clear_ball(&diagonal);
    assert(fabsf(hypotf(diagonal.vx,diagonal.vy)-8.25f)<.0001f);
    puts("Diagonal cap: 8.25 cells/s total (previous per-axis cap allowed 11.03)");
}

static void test_settling(void)
{
    km_game g=test_ball(8.8f,7.5f);
    g.vx=3.2f;
    for (unsigned i=0; i<200; ++i) { km_step(&g,0,0,6); clear_ball(&g); }
    assert(g.vx==0.f && g.x>9.56f && g.x<9.70f);
    float x=g.x;
    unsigned seed=24031;
    for (unsigned j=0; j<2400; ++j) {
        seed=seed*1664525u+1013904223u;
        float a=(int)((seed>>13)%69)-34;
        seed=seed*1664525u+1013904223u;
        float b=(int)((seed>>13)%69)-34;
        km_step(&g,.001f*a,.001f*b,25);
    }
    assert(g.x==x && g.y==7.5f && g.vx==0.f && g.vy==0.f);
    puts("Flat coast: full stop by 1.2s; no drift during 60s near-neutral jitter.");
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
    km_project(&c,(km_vec){0,.44f*1.12f,.898f*1.12f},&x,&y);
    assert(fabsf(x-.44f)<.001f && fabsf(y)<.001f);
    km_project(&c,(km_vec){0,.5f,.8660254f},&x,&y);
    assert(fabsf(x-.5f)<.0001f && fabsf(y)<.0001f); /* 30-degree input -> sin(30)=0.5 */
    assert(!km_calibrate(&c,f,f,d) && !km_calibrate(&c,f,r,r));
    assert(!km_pose_ok((km_vec){NAN,0,1}) && !km_pose_ok((km_vec){0,0,0}));
    assert(km_calibrate(&c,f,(km_vec){0,-.44f,.898f},(km_vec){.52f,0,.854f}));
    km_project(&c,(km_vec){0,-.44f,.898f},&x,&y);
    assert(x>.43f && fabsf(y)<.01f);
    test_tuning();
    test_settling();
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
