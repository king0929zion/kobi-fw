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

static int test_solve(unsigned level)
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
    for (int i = steps-1; i >= 0; --i) {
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
    printf("Level %u: %d solution steps, no wall penetration\n", level+1, steps);
    return steps;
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
    int last = 0;
    for (unsigned i=0;i<KM_LEVELS;++i) { int n = test_solve(i); assert(n>last); last=n; }
    puts("MAZE HOST PASS");
}
