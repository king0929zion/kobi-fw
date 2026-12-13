#ifndef KOBI_K2048_H
#define KOBI_K2048_H
#include <stdbool.h>
#include <stdint.h>

#define K2048_SIDE 4
#define K2048_CELLS (K2048_SIDE * K2048_SIDE)
#define K2048_NO_SPAWN (-1)
#define K2048_GOAL 11
#define K2048_MAX_EXP 30

typedef enum { K2048_LEFT, K2048_RIGHT, K2048_UP, K2048_DOWN } k2048_dir_t;
typedef struct {
    uint8_t cell[K2048_CELLS];  /* Row-major: 0 is empty; n is 2^n. */
    uint32_t score;
} k2048_t;
typedef uint32_t (*k2048_rng_t)(void);

void k2048_start(k2048_t *g, k2048_rng_t rng);
/* Return the spawned tile index; blocked swipes neither spawn nor draw randomness. */
int k2048_move(k2048_t *g, k2048_dir_t dir, k2048_rng_t rng);
bool k2048_can_move(const k2048_t *g);
bool k2048_reached_goal(const k2048_t *g);

#endif
