/* Native 2048: 4x4 touch board and one small local hi-score, no network or sensor use. */
#include "kui.h"
#include "k2048.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BOARD = 188, CELL = 42, GUTTER = 4, INSET = 4, SIDE_X = 207, SIDE_W = 103 };
#define BEST_KEY "game2048_best"

static k2048_t game;
static uint32_t best, saved_best;
static bool initialized;
static struct {
    lv_obj_t *root, *board, *tile[K2048_CELLS], *num[K2048_CELLS], *score, *best, *status;
    uint8_t shown[K2048_CELLS];
    lv_point_t begin;
    bool tracking;
} ui;

static const char *tr2048(const char *zh, const char *en) { return g_set.ui_lang == 1 ? en : zh; }
static uint32_t game_rng(void)
{
#ifdef KOBI_SIM
    /* The POSIX HAL uses rand(), whose range is narrower than esp_random(). */
    uint32_t hi = hal_rand(), lo = hal_rand();
    return (hi << 16) | (lo & UINT32_C(0xffff));
#else
    return hal_rand();
#endif
}

static lv_obj_t *card(lv_obj_t *parent, int x, int y, int w, int h, int r, lv_color_t bg)
{
    lv_obj_t *o = kui_obj(parent);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, r, 0);
    lv_obj_set_style_bg_color(o, bg, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

static lv_obj_t *score_card(lv_obj_t *root, int y, const char *label)
{
    lv_obj_t *box = card(root, SIDE_X, y, SIDE_W, 49, 11, T.sc_high);
    lv_obj_t *title = kui_label(box, label, &kobi_font_r11, T.on_surface_var);
    lv_obj_set_pos(title, 10, 5);
    lv_obj_t *value = kui_label(box, "0", &kobi_font_b16, T.on_surface);
    lv_obj_set_pos(value, 10, 20);
    return value;
}

static void colors(uint8_t n, lv_color_t *bg, lv_color_t *fg)
{
    switch (n) {
    case 0: *bg = T.sc_highest; *fg = T.on_surface; break;
    case 1: *bg = T.sc_lowest; *fg = T.on_surface; break;
    case 2: *bg = T.primary_c; *fg = T.on_primary_c; break;
    case 3: *bg = T.tertiary_c; *fg = T.on_tertiary_c; break;
    case 4: *bg = T.apricot_c; *fg = T.on_apricot_c; break;
    case 5: *bg = T.rose_c; *fg = T.on_rose_c; break;
    case 6: *bg = T.secondary_c; *fg = T.on_secondary_c; break;
    case 7: *bg = T.tertiary; *fg = T.on_tertiary; break;
    case 8: *bg = T.error_c; *fg = T.on_error_c; break;
    case 9: *bg = T.secondary; *fg = T.on_secondary; break;
    case 10: *bg = T.error; *fg = T.on_error; break;
    default: *bg = T.primary; *fg = T.on_primary; break;
    }
}

static void save_best(void)
{
    if (best > saved_best) {
        uint32_t v = best > INT32_MAX ? INT32_MAX : best;
        if (v > saved_best) hal_kv_set_i32(BEST_KEY, (int32_t)v);
        saved_best = v;
    }
}

static void corner_anim(void *obj, int32_t radius) { lv_obj_set_style_radius(obj, radius, 0); }

static void render(int spawned)
{
    for (unsigned i = 0; i < K2048_CELLS; ++i) {
        uint8_t n = game.cell[i];
        if (n == ui.shown[i] && (int)i != spawned) continue;
        ui.shown[i] = n;
        lv_color_t bg, fg;
        colors(n, &bg, &fg);
        lv_anim_delete(ui.tile[i], corner_anim);
        lv_obj_set_style_radius(ui.tile[i], 7, 0);
        lv_obj_set_style_bg_color(ui.tile[i], bg, 0);
        lv_obj_set_style_text_color(ui.num[i], fg, 0);
        char value[11] = "";
        if (n) snprintf(value, sizeof value, "%" PRIu32, UINT32_C(1) << n);
        const lv_font_t *font = n < 10 ? &kobi_font_b20 :
            n < 14 ? &kobi_font_b14 : n < 20 ? &kobi_font_b11 : &kobi_font_r11;
        lv_obj_set_style_text_font(ui.num[i], font, 0);
        lv_label_set_text(ui.num[i], value);
        if ((int)i == spawned) {
            lv_anim_t appear;
            lv_anim_init(&appear);
            lv_anim_set_var(&appear, ui.tile[i]);
            lv_anim_set_exec_cb(&appear, corner_anim);
            lv_anim_set_values(&appear, 17, 7);
            lv_anim_set_duration(&appear, 125);
            lv_anim_set_path_cb(&appear, lv_anim_path_ease_out);
            lv_anim_start(&appear);
        }
    }
    lv_label_set_text_fmt(ui.score, "%" PRIu32, game.score);
    lv_label_set_text_fmt(ui.best, "%" PRIu32, best);
    if (!k2048_can_move(&game)) {
        lv_obj_set_style_text_color(ui.status, T.error, 0);
        lv_label_set_text(ui.status, tr2048("无可移动", "No moves left"));
    } else if (k2048_reached_goal(&game)) {
        lv_obj_set_style_text_color(ui.status, T.primary, 0);
        lv_label_set_text(ui.status, tr2048("达成 2048", "2048 reached"));
    } else {
        lv_obj_set_style_text_color(ui.status, T.on_surface_var, 0);
        lv_label_set_text(ui.status, tr2048("滑动合并", "Swipe to merge"));
    }
}

static void swipe(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESS_LOST || code == LV_EVENT_INDEV_RESET) {
        ui.tracking = false;
        return;
    }
    lv_indev_t *in = lv_indev_active();
    if (!in) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    if (code == LV_EVENT_PRESSED) {
        ui.begin = p;
        ui.tracking = true;
        return;
    }
    if (code != LV_EVENT_RELEASED || !ui.tracking) return;
    ui.tracking = false;
    int dx = p.x - ui.begin.x, dy = p.y - ui.begin.y;
    if (abs(dx) < 17 && abs(dy) < 17) return;
    k2048_dir_t dir = abs(dx) >= abs(dy) ? (dx < 0 ? K2048_LEFT : K2048_RIGHT)
                                          : (dy < 0 ? K2048_UP : K2048_DOWN);
    kui_user_activity();
    int spawned = k2048_move(&game, dir, game_rng);
    if (spawned == K2048_NO_SPAWN) return;
    if (game.score > best) best = game.score;
    render(spawned);
    if (!k2048_can_move(&game)) save_best();
}

static void start_again(bool yes, void *data)
{
    (void)data;
    if (!yes || !ui.root) return;
    save_best();
    k2048_start(&game, game_rng);
    render(K2048_NO_SPAWN);
}

static void ask_restart(lv_event_t *e)
{
    (void)e;
    if (!k2048_can_move(&game)) { start_again(true, NULL); return; }
    kui_confirm(tr2048("重新开始？", "Start a new game?"), "",
        tr2048("重新开始", "Restart"), false, start_again, NULL);
}

static void create(lv_obj_t *root, void *param)
{
    (void)param;
    if (!initialized) {
        int32_t saved = hal_kv_get_i32(BEST_KEY, 0);
        best = saved_best = saved > 0 ? (uint32_t)saved : 0;
        k2048_start(&game, game_rng);
        initialized = true;
    }
    ui.root = root;
    kui_bar(root, "2048", NULL);
    ui.board = card(root, 10, 43, BOARD, BOARD, 14, T.sc_high);
    lv_obj_add_flag(ui.board, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(ui.board, swipe, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(ui.board, swipe, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(ui.board, swipe, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(ui.board, swipe, LV_EVENT_INDEV_RESET, NULL);
    for (unsigned i = 0; i < K2048_CELLS; ++i) {
        int x = INSET + (i % K2048_SIDE) * (CELL + GUTTER);
        int y = INSET + (i / K2048_SIDE) * (CELL + GUTTER);
        ui.tile[i] = card(ui.board, x, y, CELL, CELL, 7, T.sc_highest);
        ui.num[i] = kui_label(ui.tile[i], "", &kobi_font_b20, T.on_surface);
        lv_obj_center(ui.num[i]);
    }
    memset(ui.shown, UINT8_MAX, sizeof ui.shown);
    ui.score = score_card(root, 43, tr2048("本局分数", "Score"));
    ui.best = score_card(root, 100, tr2048("最高分", "Best score"));
    ui.status = kui_label(root, "", &kobi_font_r12, T.on_surface_var);
    lv_obj_set_pos(ui.status, SIDE_X, 163);
    lv_obj_set_width(ui.status, SIDE_W);
    lv_obj_set_style_text_align(ui.status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *reset = kui_btn(root, "restart", tr2048("重新开始", "Restart"), BTN_PTONAL, ask_restart, NULL);
    lv_obj_set_pos(reset, SIDE_X, 191);
    lv_obj_set_size(reset, SIDE_W, 40);
    render(K2048_NO_SPAWN);
}

static void destroy(void)
{
    save_best();
    memset(&ui, 0, sizeof ui);
}

const kui_page_def_t PAGE_GAME2048 = {"game2048", create, destroy, false};

#ifdef KOBI_SIM
/* Restart the game's process state, but retain the simulator's in-memory NVS. */
void game2048_sim_reboot(void)
{
    if (ui.root) return;
    initialized = false;
    best = saved_best = 0;
    memset(&game, 0, sizeof game);
}
void game2048_sim_state(void)
{
    printf("GAME2048 live=%d score=%" PRIu32 " best=%" PRIu32 " move=%d cells=",
        ui.root != NULL, game.score, best, k2048_can_move(&game));
    for (unsigned i = 0; i < K2048_CELLS; ++i) printf("%s%u", i ? "," : "", game.cell[i]);
    puts("");
}
#endif
