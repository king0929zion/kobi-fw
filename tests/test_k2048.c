#include "k2048.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned draws;
static uint32_t pos = UINT32_MAX, value = UINT32_MAX;
static uint32_t fake_rng(void) { return (++draws & 1) ? pos : value; }

static void start_and_noop(void)
{
    k2048_t g;
    draws = 0;
    pos = UINT32_MAX;
    value = 0;
    k2048_start(&g, fake_rng);
    assert(draws == 4 && g.score == 0 && g.cell[15] == 2 && g.cell[14] == 2);
    for (unsigned i = 0; i < 14; ++i) assert(g.cell[i] == 0);
    assert(k2048_can_move(&g) && !k2048_reached_goal(&g));

    g = (k2048_t){{1}, 17};
    int result = k2048_move(&g, K2048_LEFT, fake_rng);
    assert(result == K2048_NO_SPAWN && draws == 4 && g.cell[0] == 1 && g.score == 17);
    result = k2048_move(&g, (k2048_dir_t)-1, fake_rng);
    assert(result == K2048_NO_SPAWN && draws == 4 && g.cell[0] == 1 && g.score == 17);
}

static void merges_and_edges(void)
{
    pos = value = UINT32_MAX;
    const uint8_t merged[4] = {2, 2, 0, 0};
    k2048_t g = {{1, 1, 1, 1,  1, 1, 2, 0,  0, 1, 0, 1,  0, 0, 0, 1}, 0};
    assert(k2048_move(&g, K2048_LEFT, fake_rng) == 15);
    assert(!memcmp(g.cell, merged, 4) && !memcmp(g.cell + 4, merged, 4));
    assert(g.cell[8] == 2 && g.cell[9] == 0 && g.cell[12] == 1 && g.cell[15] == 1);
    assert(g.score == 16);

    g = (k2048_t){{1, 1, 1, 0}, 0};
    assert(k2048_move(&g, K2048_RIGHT, fake_rng) == 15);
    assert(g.cell[0] == 0 && g.cell[1] == 0 && g.cell[2] == 1 && g.cell[3] == 2 && g.score == 4);
    g = (k2048_t){{0, 1, 0, 0, 0, 1, 0, 0, 0, 1}, 0};
    assert(k2048_move(&g, K2048_DOWN, fake_rng) == 15);
    assert(g.cell[1] == 0 && g.cell[5] == 0 && g.cell[9] == 1 && g.cell[13] == 2 && g.score == 4);
    g = (k2048_t){{0, 1, 0, 0, 0, 1, 0, 0, 0, 1}, 0};
    assert(k2048_move(&g, K2048_UP, fake_rng) == 15);
    assert(g.cell[1] == 2 && g.cell[5] == 1 && g.cell[9] == 0 && g.cell[13] == 0 && g.score == 4);
}

static void end_and_continue(void)
{
    k2048_t g = {{1, 2, 1, 2,  2, 1, 2, 1,  1, 2, 1, 2,  2, 1, 2, 1}, 90};
    assert(!k2048_can_move(&g));
    unsigned before = draws;
    for (unsigned dir = K2048_LEFT; dir <= K2048_DOWN; ++dir)
        assert(k2048_move(&g, (k2048_dir_t)dir, fake_rng) == K2048_NO_SPAWN);
    assert(g.score == 90 && draws == before);
    g.cell[8] = 2;
    assert(k2048_can_move(&g));
    assert(k2048_move(&g, K2048_UP, fake_rng) >= 0 && g.score > 90);

    g = (k2048_t){{10, 10}, 0};
    assert(k2048_move(&g, K2048_LEFT, fake_rng) == 15);
    assert(g.cell[0] == 11 && g.score == 2048 && k2048_reached_goal(&g) && k2048_can_move(&g));
    assert(k2048_move(&g, K2048_RIGHT, fake_rng) >= 0 && k2048_reached_goal(&g));

    g = (k2048_t){{29, 29}, UINT32_MAX - 50};
    assert(k2048_move(&g, K2048_LEFT, fake_rng) == 15);
    assert(g.cell[0] == 30 && g.score == UINT32_MAX);
}

static uint32_t state = UINT32_C(0x73500142);
static uint32_t rng(void)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

static uint32_t mass(const k2048_t *g)
{
    uint32_t s = 0;
    for (unsigned i = 0; i < K2048_CELLS; ++i)
        if (g->cell[i]) s += UINT32_C(1) << g->cell[i];
    return s;
}

static void moves_invariants(void)
{
    k2048_t g;
    k2048_start(&g, rng);
    for (unsigned i = 0; i < 12000; ++i) {
        if (!k2048_can_move(&g)) k2048_start(&g, rng);
        k2048_t before = g;
        int spawn = k2048_move(&g, (k2048_dir_t)(rng() % 4), rng);
        assert(g.score >= before.score);
        if (spawn < 0) {
            assert(!memcmp(g.cell, before.cell, sizeof g.cell));
            assert(g.score == before.score);
        } else {
            assert(g.cell[spawn] == 1 || g.cell[spawn] == 2);
            assert(mass(&g) == mass(&before) + (UINT32_C(1) << g.cell[spawn]));
        }
    }
}

int main(void)
{
    start_and_noop();
    merges_and_edges();
    end_and_continue();
    moves_invariants();
    puts("2048 core PASS (including 12,000 deterministic moves)");
}
