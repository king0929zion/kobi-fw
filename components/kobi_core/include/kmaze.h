#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { KM_COLS = 15, KM_ROWS = 9, KM_LEVELS = 9 };
#define KM_BALL_R .28f

typedef struct { float x, y, z; } km_vec;
typedef struct { km_vec flat, right, down; } km_cal;
typedef struct {
    float x, y, vx, vy, ax, ay, gx, gy;
    float impact;       /* Peak wall-normal approach speed in the last frame, cells/s. */
    unsigned level;
    bool won;
} km_game;

char km_cell(unsigned level, int col, int row);
void km_start(km_game *g, unsigned level);
void km_stop(km_game *g);
void km_step(km_game *g, float x, float y, unsigned elapsed_ms);
bool km_pose_ok(km_vec v);
bool km_calibrate(km_cal *c, km_vec flat, km_vec right, km_vec down);
void km_project(const km_cal *c, km_vec v, float *x, float *y);
