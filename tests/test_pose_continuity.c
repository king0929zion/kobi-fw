#include "kobi_engine.h"
#include <math.h>
#include <assert.h>
#include <stdio.h>

static void match(float x, float y)
{
    assert(isfinite(x) && isfinite(y) && fabsf(x-y) < .0002f);
}

int main(void)
{
    kobi_engine_t k;
    kobi_engine_init(&k, -4, 99);
    assert(k.shape == 0 && k.expr_id == 0);
    kobi_engine_set_look(&k, NULL, 1, 0);
    for (int i = 0; i < 4096; ++i) {
        float time = 1.f + i * .047f;
        kobi_frame_t a, b;
        kobi_engine_sample(&k, time, &a);
        kobi_engine_set_shape(&k, i % KOBI_SHAPE_N, time);
        int id = i % KOBI_EXPR_N;
        kobi_engine_set_expr(&k, &KOBI_EXPRS[id], id, time);
        kobi_engine_sample(&k, time, &b);
        assert(a.n_eyes == b.n_eyes);
        for (int j = 0; j < KOBI_SAMPLES * 2; ++j) match(a.body[j], b.body[j]);
        for (int j = 0; j < a.n_eyes; ++j) {
            for (int n = 0; n < 6; ++n) match(a.eyes[j].m[n], b.eyes[j].m[n]);
            match(a.eyes[j].w, b.eyes[j].w);
            match(a.eyes[j].h, b.eyes[j].h);
        }
    }
    puts("4096 interrupted expressions and shape changes passed");
}
