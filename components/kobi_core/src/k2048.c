#include "k2048.h"
#include <string.h>

static int spawn(k2048_t *g, k2048_rng_t rng)
{
    uint8_t empty[K2048_CELLS];
    unsigned count = 0;
    for (unsigned i = 0; i < K2048_CELLS; ++i)
        if (!g->cell[i]) empty[count++] = (uint8_t)i;
    if (!count) return K2048_NO_SPAWN;
    int i = empty[((uint64_t)rng() * count) >> 32];
    g->cell[i] = rng() < UINT32_C(429496730) ? 2 : 1;  /* 10% four, 90% two. */
    return i;
}

void k2048_start(k2048_t *g, k2048_rng_t rng)
{
    memset(g, 0, sizeof(*g));
    spawn(g, rng);
    spawn(g, rng);
}

/* Read each lane from the edge it moves towards. */
static unsigned index_of(k2048_dir_t dir, unsigned lane, unsigned offset)
{
    unsigned opposite = K2048_SIDE - 1 - offset;
    switch (dir) {
    case K2048_LEFT:  return lane * K2048_SIDE + offset;
    case K2048_RIGHT: return lane * K2048_SIDE + opposite;
    case K2048_UP:    return offset * K2048_SIDE + lane;
    case K2048_DOWN:  return opposite * K2048_SIDE + lane;
    }
    return 0;
}

int k2048_move(k2048_t *g, k2048_dir_t dir, k2048_rng_t rng)
{
    if ((unsigned)dir > K2048_DOWN) return K2048_NO_SPAWN;
    bool changed = false;
    for (unsigned lane = 0; lane < K2048_SIDE; ++lane) {
        uint8_t packed[K2048_SIDE];
        uint8_t out[K2048_SIDE] = {0};
        unsigned n = 0, wr = 0;
        for (unsigned i = 0; i < K2048_SIDE; ++i) {
            uint8_t tile = g->cell[index_of(dir, lane, i)];
            if (tile) packed[n++] = tile;
        }
        for (unsigned i = 0; i < n; ++i) {
            uint8_t tile = packed[i];
            if (i + 1 < n && tile == packed[i + 1] && tile < K2048_MAX_EXP) {
                ++i;  /* Consume both input tiles. The resulting tile is never read again this turn. */
                uint32_t points = UINT32_C(1) << ++tile;
                g->score = points > UINT32_MAX - g->score ? UINT32_MAX : g->score + points;
            }
            out[wr++] = tile;
        }
        for (unsigned i = 0; i < K2048_SIDE; ++i) {
            unsigned at = index_of(dir, lane, i);
            if (g->cell[at] != out[i]) changed = true;
            g->cell[at] = out[i];
        }
    }
    return changed ? spawn(g, rng) : K2048_NO_SPAWN;
}

bool k2048_can_move(const k2048_t *g)
{
    bool empty = false, filled = false;
    for (unsigned i = 0; i < K2048_CELLS; ++i) {
        uint8_t tile = g->cell[i];
        if (!tile) { empty = true; continue; }
        filled = true;
        if (tile >= K2048_MAX_EXP) continue;
        if ((i % K2048_SIDE != K2048_SIDE - 1 && g->cell[i + 1] == tile)
            || (i + K2048_SIDE < K2048_CELLS && g->cell[i + K2048_SIDE] == tile)) return true;
    }
    return empty && filled;
}

bool k2048_reached_goal(const k2048_t *g)
{
    for (unsigned i = 0; i < K2048_CELLS; ++i)
        if (g->cell[i] >= K2048_GOAL) return true;
    return false;
}
