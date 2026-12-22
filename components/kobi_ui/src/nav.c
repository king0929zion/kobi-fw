/* 导航：单前台页面栈 + 转场（原型 src/nav.js） */
#include "kui.h"
#include <string.h>
#include <math.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif
#define MAXSTACK 12
typedef struct {
    const kui_page_def_t *def;
    void *param;
    lv_obj_t *still;
    lv_obj_t *root;      /* 页面根对象 */
    lv_obj_t *clip;      /* 容器变换时的裁剪容器 */
    nav_via_t via;
    lv_area_t from; bool has_from; lv_color_t tint;
    lv_obj_t *veil;      /* 转场遮罩：同色矩形 + 透明度（代替整页 opacity，C5 无 GPU，不生成离屏图层） */
} entry_t;

static entry_t s_stack[MAXSTACK];
static int s_n;
static lv_obj_t *s_scr, *s_pages, *s_kobi_layer, *s_overlay;
static bool (*s_icon_rect)(const char *, lv_area_t *, lv_color_t *);

/* ---- 弹簧驱动的动画 ---- */
typedef struct kanim_s {
    spring_t sp; lv_timer_t *t; uint32_t last;
    void (*apply)(float p, void *ud); void (*done)(void *ud); void *ud;
} kanim_t;
static bool page_settled(const kanim_t *a);
static void kanim_tick(lv_timer_t *t)
{
    kanim_t *a = (kanim_t *)lv_timer_get_user_data(t);
    uint32_t now = lv_tick_get();
    float dt = (now - a->last) / 1000.f; a->last = now;
    /* Advance by elapsed time even after a slow SPI frame. spring_step substeps at 240 Hz. */
    extern int kapi_anim_speed(void);
    dt = fminf(dt, .048f) * kapi_anim_speed() / 100.f;
    spring_step(&a->sp, dt);
    bool fin = page_settled(a) || spring_idle(&a->sp) ||
        (fabsf(a->sp.x - a->sp.t) < .5f / KUI_W && fabsf(a->sp.v) < .08f);
    if (fin) a->sp.x = a->sp.t;
    a->apply(a->sp.x, a->ud);
    if (fin) {
        lv_timer_delete(t);
        void (*d)(void *) = a->done; void *ud = a->ud;
        lv_free(a);
        if (d) d(ud);
    }
}
static kanim_t *kanim_start(float from, float to, float vel, float k, float z, void (*apply)(float, void *), void (*done)(void *), void *ud)
{
    kanim_t *a = (kanim_t *)lv_malloc(sizeof(kanim_t));
    if (!a) { apply(to,ud); if (done) done(ud); return NULL; }
    a->sp = spring_mk(from, k, z); a->sp.t = to; a->sp.v = vel;
    a->apply = apply; a->done = done; a->ud = ud; a->last = lv_tick_get();
    apply(from, ud); a->last = lv_tick_get();
    a->t = lv_timer_create(kanim_tick, 15, a);
    if (!a->t) { lv_free(a); apply(to,ud); if (done) done(ud); return NULL; }
    return a;
}
static void kanim_stop(kanim_t *a) { if (!a) return; lv_timer_delete(a->t); lv_free(a); }
/* r4.2：给页面用的弹簧动画（与原型 Spring 同一积分；返回句柄可 nav_anim_stop） */
void *nav_anim(float from, float to, float vel, float k, float z, void (*apply)(float, void *), void (*done)(void *), void *ud) { return kanim_start(from, to, vel, k, z, apply, done, ud); }
void nav_anim_stop(void *h) { kanim_stop((kanim_t *)h); }

/* ---- 层 ---- */
lv_obj_t *nav_layer(void) { return s_pages; }
lv_obj_t *nav_overlay(void) { return s_overlay; }
lv_obj_t *nav_kobi_layer(void) { return s_kobi_layer; }
void nav_set_icon_rect_fn(bool (*fn)(const char *, lv_area_t *, lv_color_t *)) { s_icon_rect = fn; }

static lv_obj_t *mk_layer(lv_obj_t *p)
{
    lv_obj_t *o = kui_obj(p);
    lv_obj_set_size(o, KUI_W, KUI_H);
    lv_obj_set_pos(o, 0, 0);
    return o;
}
void nav_init(lv_obj_t *scr)
{
    s_scr = scr;
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(scr, T.desk_bg, 0);
    s_pages = mk_layer(scr);
    s_kobi_layer = mk_layer(scr);
    s_overlay = mk_layer(scr);
}

const char *nav_top_id(void) { return s_n ? s_stack[s_n - 1].def->id : ""; }

static bool is_desk_target(const char *id) { return !strcmp(id, "ai") || !strcmp(id, "apps") || !strcmp(id, "control"); }

static void sync_system(void)
{
    const char *id = nav_top_id();
    bool desk = !strcmp(id, "desktop"), ai = !strcmp(id, "ai");
    lv_obj_set_style_bg_color(s_scr, (desk || ai) ? T.desk_bg : T.bg, 0);
    if (KOBI) {
        if (desk) { kobi_set_pos(KOBI, 160, 118, 1); kobi_set_visible(KOBI, true); aik_leave(); desk_kobi_set_enabled(!boot_running()); }
        else if (ai) { kobi_set_pos(KOBI, 58, 112, .62f * 150 / 136); kobi_set_visible(KOBI, true); desk_kobi_set_enabled(false); aik_enter(); }
        else { kobi_set_visible(KOBI, false); desk_kobi_set_enabled(false); aik_leave(); }
    }
}

/* Keep the original tree and pointer capture alive. Snapshot ownership follows
 * the overlay through stack entry copies, including gesture cancellation. */
static void free_still(lv_event_t *ev)
{
    lv_draw_buf_t *b = lv_event_get_user_data(ev);
    lv_image_cache_drop(b);
    lv_draw_buf_destroy(b);
}
static void freeze(entry_t *e)
{
    if (!e || !e->root || e->still || e->def->clear || e->def == &PAGE_WEATHER) return;
#ifdef ESP_PLATFORM
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < 1536*1024 ||
        heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < 512*1024) return;
#endif
    lv_obj_update_layout(e->root);
    lv_draw_buf_t *b = lv_snapshot_take(e->root,LV_COLOR_FORMAT_RGB565);
    if (!b) return;
    e->still = lv_image_create(e->root);
    if (!e->still) { lv_draw_buf_destroy(b); return; }
    lv_obj_add_flag(e->still,LV_OBJ_FLAG_FLOATING|LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_remove_flag(e->still,LV_OBJ_FLAG_CLICKABLE);
    lv_image_set_src(e->still,b);
    if (!lv_obj_add_event_cb(e->still,free_still,LV_EVENT_DELETE,b)) {
        lv_obj_delete(e->still);
        e->still = NULL;
        lv_image_cache_drop(b);
        lv_draw_buf_destroy(b);
    }
}
static void thaw(entry_t *e)
{
    if (e->still) { lv_obj_delete(e->still); e->still = NULL; }
}
static void mount(entry_t *e)
{
    e->still = NULL;
    e->root = lv_obj_create(s_pages);
    lv_obj_remove_style_all(e->root);
    lv_obj_set_size(e->root, KUI_W, KUI_H);
    lv_obj_remove_flag(e->root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(e->root, LV_OBJ_FLAG_CLICKABLE);   /* 页面吃掉点击，避免穿透 */
    if (!e->def->clear) {
        lv_obj_set_style_bg_color(e->root, !strcmp(e->def->id, "desktop") ? T.desk_bg : T.bg, 0);
        lv_obj_set_style_bg_opa(e->root, LV_OPA_COVER, 0);
    }
    e->clip = NULL; e->veil = NULL;
    e->def->create(e->root, e->param);
}
static void unmount(entry_t *e)
{
    if (!e->root) return;
    thaw(e);
    if (e->def->destroy) e->def->destroy();
    lv_obj_t *o = e->clip ? e->clip : e->root;
    lv_obj_delete(o);
    e->root = NULL; e->clip = NULL; e->veil = NULL;
}
static void veil_set(entry_t *e, float a, lv_color_t c)
{
    if (!e || !e->root) return;
    lv_opa_t o = (lv_opa_t)(LV_CLAMP(0, a, 1) * 255);
    if (!e->veil) {
        if (!o) return;
        e->veil = kui_obj(e->root);
        lv_obj_add_flag(e->veil, LV_OBJ_FLAG_IGNORE_LAYOUT | LV_OBJ_FLAG_FLOATING);
        lv_obj_set_size(e->veil, KUI_W, KUI_H); lv_obj_set_pos(e->veil, 0, 0);
        lv_obj_add_flag(e->veil, LV_OBJ_FLAG_CLICKABLE);   /* 转场中吃掉点击 */
    }
    if (lv_obj_get_style_bg_opa(e->veil,0)==o && lv_color_eq(lv_obj_get_style_bg_color(e->veil,0),c)) return;
    lv_obj_set_style_bg_color(e->veil, c, 0);
    lv_obj_set_style_bg_opa(e->veil, o, 0);
    if (lv_obj_get_child(e->root,-1)!=e->veil) lv_obj_move_foreground(e->veil);
}
static void clean(entry_t *e)
{
    if (!e || !e->root) return;
    thaw(e);
    lv_obj_set_style_translate_x(e->root, 0, 0);
    lv_obj_set_style_translate_y(e->root, 0, 0);
    lv_obj_set_style_opa(e->root, LV_OPA_COVER, 0);
    if (e->veil) { lv_obj_delete(e->veil); e->veil = NULL; }
}
static lv_color_t page_bg(entry_t *e) { return e && e->def && !strcmp(e->def->id, "desktop") ? T.desk_bg : T.bg; }

/* ---------------- 应用内导航：轻微水平位移 + 淡入 ---------------- */
typedef struct { entry_t *in, *out; int dir; bool fade; } sub_t;
static sub_t s_sub;
static kanim_t *s_trans;
bool nav_transition_active(void) { return s_trans != NULL; }
static void sub_apply(float p, void *ud)
{
    /* 原型：入页 translateX((1-p)*28*dir) + opacity min(1,p*1.4)；出页 translateX(-p*28*dir) + opacity 1-p*1.6。
     * 固件：入页在上层不透明，用同色遮罩代替入页透明度（出页被入页盖住，不再单独淡出），只平移不做整页 opacity。
     * fade（原型 opacity + scale .96→1）：只做遮罩淡入，不缩放（缩放需离屏图层）。 */
    sub_t *s = (sub_t *)ud;
    if (s->fade) { veil_set(s->in, 1 - p, page_bg(s->in)); return; }
    if (s->in->root) {
        lv_obj_set_style_translate_x(s->in->root, (int32_t)((1 - p) * 28 * s->dir), 0);
        veil_set(s->in, 1 - p * 1.4f, page_bg(s->in));
    }
    if (s->out->root) lv_obj_set_style_translate_x(s->out->root, (int32_t)(-p * 28 * s->dir), 0);
}
static entry_t s_dead;   /* 已出栈、动画中仍显示的页面 */
static void sub_done(void *ud)
{
    sub_t *s = (sub_t *)ud;
    s_trans = NULL;
    unmount(s->out);
    clean(s->in);
}
static void finish_pending(void)
{
    if (s_trans) {
        /* 新导航打断正在进行的转场：直接跳到终点 */
        kanim_t *a = s_trans; s_trans = NULL;
        a->apply(a->sp.t, a->ud);
        void (*d)(void *) = a->done; void *ud = a->ud;
        kanim_stop(a);
        if (d) d(ud);
    }
}

/* ---------------- 容器变换：从图标展开 / 收回 ---------------- */
typedef struct { entry_t *app, *base; bool open; lv_area_t r; lv_obj_t *tint; } cont_t;
static cont_t s_cont;
static void cont_apply(float p, void *ud)
{
    cont_t *c = (cont_t *)ud;
    float q = LV_CLAMP(0.f,1.f-p,1.f);
    int x1 = (int)(c->r.x1 * q), y1 = (int)(c->r.y1 * q);
    int x2 = (int)(KUI_W - (KUI_W - 1 - c->r.x2) * q), y2 = (int)(KUI_H - (KUI_H - 1 - c->r.y2) * q);
    if (c->app->clip) {
        lv_obj_set_pos(c->app->clip, x1, y1);
        lv_obj_set_size(c->app->clip, x2 - x1, y2 - y1);
        lv_obj_set_pos(c->app->root, -x1, -y1);
    }
    if (c->tint) {
        lv_opa_t opacity = (lv_opa_t)(LV_CLAMP(0, 1 - p * 1.8f, 1) * 255);
        if (lv_obj_get_style_bg_opa(c->tint,0) != opacity)
            lv_obj_set_style_bg_opa(c->tint,opacity,0);
    }
    /* 原型：底页 opacity 1-.6p（+scale .95）→ 固件：底页上叠 60% 的背景色遮罩，不缩放 */
    if (c->base && c->base->root) veil_set(c->base, .6f * p, T.bg);
}
/* Stop consuming touches once the remaining movement is subpixel.
 * A 28px push needs a different cutoff from a full-width reveal. */
static bool page_settled(const kanim_t *a)
{
    if (a != s_trans) return false;
    float distance = fabsf(a->sp.x - a->sp.t);
    if (a->apply == sub_apply) return distance < (s_sub.fade ? 1.f/255 : .5f/28);
    return a->apply == cont_apply && distance * KUI_W < 1.f;
}
static void cont_done(void *ud)
{
    cont_t *c = (cont_t *)ud;
    s_trans = NULL;
    if (c->tint) { lv_obj_delete(c->tint); c->tint = NULL; }
    if (c->open) {
        /* 把页面从裁剪容器里移回页面层 */
        if (c->app->clip) {
            lv_obj_set_parent(c->app->root, s_pages);
            lv_obj_set_pos(c->app->root, 0, 0);
            lv_obj_delete(c->app->clip); c->app->clip = NULL;
        }
        thaw(c->app);
        unmount(c->base);
    } else {
        unmount(c->app);
        clean(c->base);
    }
}
static void wrap_clip(entry_t *e, lv_color_t tint, lv_obj_t **tint_out)
{
    /* 矩形裁剪容器：不开 clip_corner（圆角裁剪会生成离屏图层），原型 14→2px 的圆角在固件里省略 */
    lv_obj_t *clip = kui_obj(s_pages);
    lv_obj_set_parent(e->root, clip);
    e->clip = clip;
    lv_obj_t *t = kui_obj(clip);
    lv_obj_set_size(t, KUI_W, KUI_H);
    lv_obj_add_flag(t, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_style_bg_color(t, tint, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    *tint_out = t;
}

/* ---------------- 公共 API ---------------- */
static void settle_gestures(void);
static void go(const kui_page_def_t *def, void *param, nav_via_t via, const lv_area_t *from, lv_color_t tint)
{
    settle_gestures();
    finish_pending();
    if (s_n >= MAXSTACK) return;
    /* r4.0：页面模块状态是静态的，同一页不能叠两层（语音工具「打开页面」、App 远程跳转都可能重复打开）：已在顶层时原地重建 */
    if (s_n && s_stack[s_n - 1].def == def) { s_stack[s_n - 1].param = param; nav_rebuild(); return; }
    entry_t *prev = s_n ? &s_stack[s_n - 1] : NULL;
    entry_t *e = &s_stack[s_n++];
    memset(e, 0, sizeof *e);
    e->def = def; e->param = param; e->via = via;
    if (from) { e->from = *from; e->has_from = true; e->tint = tint; }
    mount(e);
    sync_system();
    if (!prev) return;
    freeze(e);
    if (via == VIA_APP && from) {
        s_cont = (cont_t){e, prev, true, *from, NULL};
        wrap_clip(e, tint, &s_cont.tint);
        s_trans = kanim_start(0, 1, 0, 520, .92f, cont_apply, cont_done, &s_cont);
    } else {
        s_sub = (sub_t){e, prev, 1, via == VIA_FADE};
        s_trans = kanim_start(0, 1, 0, via == VIA_FADE ? 800 : 700, via == VIA_FADE ? 1.f : .9f, sub_apply, sub_done, &s_sub);
    }
}
void nav_go(const kui_page_def_t *def, void *param, nav_via_t via) { go(def, param, via, NULL, lv_color_black()); }
void nav_go_from(const kui_page_def_t *def, void *param, const lv_area_t *from, lv_color_t tint) { go(def, param, VIA_APP, from, tint); }
bool nav_try_go_public(const kui_page_def_t *def)
{
    if (!def || !s_n || nav_transition_active() || nav_desk_active() || nav_sheet_active() || kui_keyboard_is_open()) return false;
    if (s_stack[s_n - 1].def == def) return true;
    if (s_n >= MAXSTACK) return false;
    for (int i = 0; i < s_n - 1; i++) if (s_stack[i].def == def) return false;
    go(def, NULL, VIA_SUB, NULL, lv_color_black());
    return s_stack[s_n - 1].def == def;
}

void nav_back(void)
{
    if (kui_keyboard_is_open()) return;
    settle_gestures();
    finish_pending();
    if (s_n <= 1) return;
    entry_t cur = s_stack[--s_n];
    entry_t *prev = &s_stack[s_n - 1];
    if (!strcmp(cur.def->id, "notif")) { s_n++; nav_sheet_close(); return; }   /* r4.2：通知中心按原型上滑收起 */
    if (is_desk_target(cur.def->id) && !strcmp(prev->def->id, "desktop")) {
        /* 从桌面目标页返回：反向连续运动 */
        s_dead = cur;
        s_n++;   /* desk 逻辑自己处理出栈 */
        nav_desk_back_drag(0, 0, 0);
        nav_desk_release(0, 0);
        return;
    }
    s_dead = cur;
    mount(prev);
    sync_system();
    freeze(prev);
    if (cur.via == VIA_APP) {
        lv_obj_move_background(prev->root);
        lv_area_t r; lv_color_t tint = cur.tint; bool have = false;
        if (s_icon_rect && s_icon_rect(cur.def->id, &r, &tint)) have = true;
        else if (cur.has_from) { r = cur.from; have = true; }
        if (have) {
            s_cont = (cont_t){&s_dead, prev, false, r, NULL};
            /* 当前页包进裁剪容器 */
            wrap_clip(&s_dead, tint, &s_cont.tint);
            lv_obj_set_style_bg_opa(s_cont.tint, 0, 0);
            s_trans = kanim_start(1, 0, 0, 520, .92f, cont_apply, cont_done, &s_cont);
            return;
        }
        lv_obj_move_foreground(prev->root);
        s_sub = (sub_t){prev, &s_dead, -1, true};
        s_trans = kanim_start(0, 1, 0, 800, 1.f, sub_apply, sub_done, &s_sub);
        return;
    }
    s_sub = (sub_t){prev, &s_dead, -1, cur.via == VIA_FADE};
    /* r4.2：fade 返回与进入同为原型 SPR.fxDef（k800 ζ1）；sub 为 SPR.def（k700 ζ.9） */
    s_trans = kanim_start(0, 1, 0, cur.via == VIA_FADE ? 800 : 700, cur.via == VIA_FADE ? 1.f : .9f, sub_apply, sub_done, &s_sub);
}

void nav_home(void)
{
    kui_overlays_close();   /* r2：菜单、弹窗、键盘随回桌面一起关闭 */
    settle_gestures();
    finish_pending();
    while (s_n > 1) { unmount(&s_stack[s_n - 1]); s_n--; }
    if (s_n == 1 && !s_stack[0].root) mount(&s_stack[0]);
    sync_system();
}

void nav_rebuild(void)
{
    settle_gestures();
    finish_pending();
    if (!s_n) return;
    entry_t *e = &s_stack[s_n - 1];
    unmount(e);
    mount(e);
    sync_system();
}

/* ================= 桌面三方向导航（跟手 + 弹簧完成/回弹） ================= */
typedef struct { const kui_page_def_t *tgt; entry_t *desk_e, *tgt_e; float p; kanim_t *anim; bool back_mode; } desk_t;
static desk_t D;
static const float DIST_AI = 150, DIST_APPS = 320, DIST_CTRL = 240;
bool nav_desk_active(void) { return D.tgt != NULL; }

static void desk_apply_p(float p, void *ud)
{
    (void)ud;
    D.p = p;
    kobi_cached(KOBI,true);
    desk_apply(D.tgt->id, p);
    lv_obj_t *d = D.desk_e && D.desk_e->root ? D.desk_e->root : NULL;
    lv_obj_t *g = D.tgt_e && D.tgt_e->root ? D.tgt_e->root : NULL;
    if (!strcmp(D.tgt->id, "apps")) {
        if (d) lv_obj_set_style_translate_x(d, lroundf(p * 320), 0);
        if (g) lv_obj_set_style_translate_x(g, lroundf(p * 320) - 320, 0);
    } else if (!strcmp(D.tgt->id, "control")) {
        if (d) lv_obj_set_style_translate_y(d, -lroundf(p * 240), 0);
        if (g) lv_obj_set_style_translate_y(g, 240 - lroundf(p * 240), 0);
    }
}
void nav_desk_begin(const char *target)
{
    finish_pending();
    if (!s_n || s_n >= MAXSTACK || nav_sheet_active() || strcmp(nav_top_id(), "desktop")) return;
    if (D.tgt) settle_gestures();
    const kui_page_def_t *def = !strcmp(target, "ai") ? &PAGE_AI : !strcmp(target, "apps") ? &PAGE_APPS : &PAGE_CONTROL;
    D.tgt = def; D.back_mode = false;
    D.desk_e = &s_stack[s_n - 1];
    static entry_t tgt;
    memset(&tgt, 0, sizeof tgt);
    tgt.def = def; tgt.via = VIA_DESK;
    mount(&tgt);
    D.tgt_e = &tgt;
    freeze(&tgt);
    desk_kobi_set_enabled(false);
    lv_obj_set_style_bg_color(s_scr, T.desk_bg, 0);
    desk_apply_p(0, NULL);
}
void nav_desk_drag(float p) { if (D.tgt) desk_apply_p(p, NULL); }

static void catch_arm(void); static void catch_disarm(void);
static void desk_finish(void *ud)
{
    (void)ud;
    D.anim = NULL;
    catch_disarm();
    if (D.p >= .5f) {
        /* 进入目标页 */
        if (D.back_mode) { unmount(D.desk_e); clean(D.tgt_e); }
        else {
            unmount(D.desk_e);
            s_stack[s_n - 1] = *D.desk_e;   /* 桌面条目保留在栈里（未挂载） */
            entry_t t = *D.tgt_e;
            s_stack[s_n++] = t;
            clean(&s_stack[s_n - 1]);
        }
    } else {
        if (D.back_mode) {
            /* 返回桌面：目标页出栈 */
            unmount(&s_stack[s_n - 1]);
            s_n--;
        } else unmount(D.tgt_e);
        clean(&s_stack[s_n - 1]);
    }
    kobi_cached(KOBI, false);
    D.tgt = NULL;
    sync_system();
}
void nav_desk_release(float p, float vel)
{
    if (!D.tgt) return;
    (void)p;
    float dist = !strcmp(D.tgt->id, "ai") ? DIST_AI : !strcmp(D.tgt->id, "apps") ? DIST_APPS : DIST_CTRL;
    bool commit = D.back_mode ? (p >= .5f) : ((D.p > .38f && vel > -.3f) || vel > .45f);
    if (D.back_mode) commit = p > .5f;
    if (D.anim) kanim_stop(D.anim);
    D.anim = kanim_start(D.p, commit ? 1 : 0, vel * 1000 / dist, 520, .9f, desk_apply_p, desk_finish, NULL);
    if (D.anim) catch_arm();
}
/* r4.1：手势被取消（输入被其他控件 / 通知接管，LV_EVENT_PRESS_LOST）：不提交导航，弹回原处 */
void nav_desk_cancel(void)
{
    if (!D.tgt) return;
    if (D.anim) kanim_stop(D.anim);
    D.anim = kanim_start(D.p, D.back_mode ? 1 : 0, 0, 360, .9f, desk_apply_p, desk_finish, NULL);
}
/* 从目标页返回桌面（返回键或控制中心把手下拉）。phase: 0 开始 1 移动 2 结束 */
void nav_desk_back_drag(int phase, float dy, float vy)
{
    static float pb;
    if (phase == 0) {
        finish_pending();
        if (D.tgt) { kanim_stop(D.anim); D.anim = NULL; pb = D.p; return; }
        if (s_n < 2 || nav_sheet_active() || !is_desk_target(nav_top_id()) ||
            strcmp(s_stack[s_n - 2].def->id, "desktop")) return;
        entry_t *cur = &s_stack[s_n - 1];
        entry_t *prev = &s_stack[s_n - 2];
        D.tgt = cur->def; D.tgt_e = cur; D.desk_e = prev; D.back_mode = true;
        mount(prev);
        lv_obj_move_background(prev->root);
        freeze(cur);
        if (strcmp(cur->def->id,"ai")) kobi_set_visible(KOBI,true);
        lv_obj_set_style_bg_color(s_scr, T.desk_bg, 0);
        desk_apply_p(1, NULL);
        pb = 1;
        return;
    }
    if (!D.tgt || D.anim) return;
    if (phase == 1) { float p = pb - dy / 240.f; desk_apply_p(LV_CLAMP(0, p, 1), NULL); return; }
    bool back = D.p < .7f || vy > .4f;
    if (D.anim) kanim_stop(D.anim);
    D.anim = kanim_start(D.p, back ? 0 : 1, -vy * 1000 / 240, 520, .9f, desk_apply_p, desk_finish, NULL);
    if (D.anim) catch_arm();
}
void nav_back_cb(lv_event_t *e) { (void)e; nav_back(); }

/* ================= r4.2 交互还原（docs/INTERACTION-PARITY-r4.2.md） ================= */
/* ---- 桌面转场动画进行中被新手势接管（原型 main.js：Desk.sp && Desk.t 时 pointerdown → Desk.grab()，p0 = 当前进度） ----
 * 动画期间在覆盖层放一个全屏透明「接手层」，按下即停住弹簧、从当前进度继续跟手，松手按原型规则完成或回弹。 */
static lv_obj_t *s_catch;
static struct { bool on; lv_point_t p0, last; uint32_t tl; float vx, vy, pp; } GR;
static void catch_ev(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    lv_indev_t *in = lv_indev_active(); lv_point_t pt = GR.last; if (in) lv_indev_get_point(in, &pt);
    uint32_t now = lv_tick_get();
    if (c == LV_EVENT_PRESSED) {
        if (!D.tgt || !D.anim) return;
        kanim_stop(D.anim); D.anim = NULL;
        GR = (typeof(GR)){true, pt, pt, now, 0, 0, D.p};
        return;
    }
    if (!GR.on || !D.tgt) return;
    if (c == LV_EVENT_PRESSING) {
        nav_vel_update(&GR.vx, &GR.vy, &GR.last, &GR.tl, pt, now);
        float dx = pt.x - GR.p0.x, dy = pt.y - GR.p0.y, raw = !strcmp(D.tgt->id, "ai") ? -dx : !strcmp(D.tgt->id, "apps") ? dx : -dy;
        float dist = !strcmp(D.tgt->id, "ai") ? DIST_AI : !strcmp(D.tgt->id, "apps") ? DIST_APPS : DIST_CTRL;
        float p = LV_CLAMP(-.08f, GR.pp + raw / dist, 1.04f); if (p < 0) p *= .3f;
        desk_apply_p(p, NULL);
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        GR.on = false;   /* 原型 main.js 接手路径：速度不做停顿归零 */
        float v = !strcmp(D.tgt->id, "ai") ? -GR.vx : !strcmp(D.tgt->id, "apps") ? GR.vx : -GR.vy;
        float dist = !strcmp(D.tgt->id, "ai") ? DIST_AI : !strcmp(D.tgt->id, "apps") ? DIST_APPS : DIST_CTRL;
        bool commit = c == LV_EVENT_RELEASED && ((D.p > .38f && v > -.3f) || v > .45f);
        if (c == LV_EVENT_PRESS_LOST) commit = D.back_mode;   /* 取消：回到手势开始前的那一边 */
        D.anim = kanim_start(D.p, commit ? 1 : 0, v * 1000 / dist, 520, .9f, desk_apply_p, desk_finish, NULL);
    }
}
static void catch_arm(void)
{
    if (s_catch || !D.tgt) return;
    s_catch = kui_obj(s_overlay); lv_obj_set_size(s_catch, KUI_W, KUI_H); lv_obj_set_pos(s_catch, 0, 0);
    lv_obj_add_flag(s_catch, LV_OBJ_FLAG_CLICKABLE); lv_obj_remove_flag(s_catch, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_catch, catch_ev, LV_EVENT_ALL, NULL);
}
static void catch_disarm(void) { if (s_catch && !GR.on) { lv_obj_delete_async(s_catch); s_catch = NULL; } }
bool nav_desk_grab_armed(void) { return s_catch != NULL; }

/* ---- 速度估计（原型 ui.js onDrag：每个移动样本 v = .7v + .3·Δ/Δt，px/ms；松手前 90 ms 没有移动 → 速度归零） ---- */
void nav_vel_update(float *vx, float *vy, lv_point_t *last, uint32_t *tl, lv_point_t pt, uint32_t now)
{
    uint32_t dt = now - *tl; if (dt < 1) dt = 1;
    if (pt.x == last->x && pt.y == last->y) return;   /* LVGL 按住不动也会发 PRESSING：不算样本，保留时间戳给「停顿」判定 */
    *vx = .7f * *vx + .3f * (pt.x - last->x) / (float)dt;
    *vy = .7f * *vy + .3f * (pt.y - last->y) / (float)dt;
    *last = pt; *tl = now;
}

/* ---- 通知中心：顶边下拉跟手打开 / 上滑跟手收起（原型 services.js NC：translateY((p-1)·240)，SPR.def k700 ζ.9，
 *      打开 (p>.3 || vy>.4) && vy>-.3；收起 p<.75 || vy<-.35）。拖动期间面板放在覆盖层，盖住 Kobi（原型 ncLayer 在 kobiLayer 之上） ---- */
static struct { entry_t *e; float p, pb; kanim_t *anim; bool on, opening; } SH;
static void sheet_apply(float p, void *ud) { (void)ud; SH.p = p; if (SH.e && SH.e->root) lv_obj_set_style_translate_y(SH.e->root, (int32_t)lroundf((p - 1) * KUI_H), 0); }
static void sheet_done(void *ud)
{
    (void)ud; SH.anim = NULL; SH.on = false;
    entry_t *top = &s_stack[s_n - 1];
    if (top->root && lv_obj_get_parent(top->root) != s_pages) lv_obj_set_parent(top->root, s_pages);
    if (SH.p >= .5f) { if (s_n >= 2) unmount(&s_stack[s_n - 2]); clean(top); }
    else { unmount(top); s_n--; clean(&s_stack[s_n - 1]); }
    SH.e = NULL;
    sync_system();
}
bool nav_sheet_active(void) { return SH.on; }
float nav_sheet_p(void) { return SH.on ? SH.p : -1; }
float nav_desk_p(void) { return D.tgt ? D.p : -1; }
void nav_sheet_drag(const kui_page_def_t *def, int phase, float dy, float vy)
{
    if (phase == 0) {
        if (D.tgt || !s_n || (SH.on && !SH.anim)) return;
        finish_pending();
        if (SH.anim) { kanim_stop(SH.anim); SH.anim = NULL; SH.pb = SH.p; SH.on = true; return; }   /* 动画中接手 */
        if (s_n && s_stack[s_n - 1].def == def) {          /* 已打开：收起 */
            if (s_n < 2) return;
            entry_t *prev = &s_stack[s_n - 2];
            if (!prev->root) { mount(prev); lv_obj_move_background(prev->root); }
            SH.e = &s_stack[s_n - 1]; SH.pb = 1; SH.opening = false;
            if (!strcmp(prev->def->id, "desktop")) kobi_set_visible(KOBI, true);
        } else {                                            /* 打开：压栈，先放在覆盖层 */
            if (s_n >= MAXSTACK) return;
            entry_t *e = &s_stack[s_n++]; memset(e, 0, sizeof *e); e->def = def; e->via = VIA_FADE;
            mount(e); SH.e = e; SH.pb = 0; SH.opening = true;
        }
        lv_obj_set_parent(SH.e->root, s_overlay); lv_obj_move_background(SH.e->root);
        SH.on = true; sheet_apply(SH.pb, NULL);
        return;
    }
    if (!SH.on || !SH.e || SH.anim) return;
    if (phase == 1) { sheet_apply(LV_CLAMP(0, SH.pb + dy / KUI_H, 1), NULL); return; }
    bool open = SH.opening ? ((SH.p > .3f || vy > .4f) && vy > -.3f) : !(SH.p < .75f || vy < -.35f);
    if (phase == 3) open = !SH.opening;                     /* 取消（PRESS_LOST）：回到开始前 */
    SH.anim = kanim_start(SH.p, open ? 1 : 0, vy * 1000 / KUI_H, 700, .9f, sheet_apply, sheet_done, NULL);
}
void nav_sheet_close(void)
{
    if (s_n < 2) return;
    nav_sheet_drag(s_stack[s_n - 1].def, 0, 0, 0);
    if (!SH.on) return;
    SH.opening = false;
    SH.anim = kanim_start(SH.p, 0, 0, 700, .9f, sheet_apply, sheet_done, NULL);
}

/* System navigation can interrupt a live touch or spring. Restore the source
 * before reusing any stack slot, including the transient notification root. */
static void settle_gestures(void)
{
    if (D.tgt) {
        kanim_stop(D.anim);
        D.anim = NULL;
        GR.on = false;
        desk_apply_p(D.back_mode ? 1 : 0, NULL);
        desk_finish(NULL);
    }
    if (SH.on) {
        kanim_stop(SH.anim);
        SH.anim = NULL;
        sheet_apply(SH.opening ? 0 : 1, NULL);
        sheet_done(NULL);
    }
}
