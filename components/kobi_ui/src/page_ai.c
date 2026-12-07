/* AI 对话（原型 src/ai.js）：左 Kobi、右滚动文字、底部键盘 / 按住说话 / 播放。
 * 真实请求 OpenAI 兼容 API；未配置时显示「未配置」，不伪造回复。 */
#include "kui.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>

#define MAXMSG 40
typedef struct { bool ai; char *text; bool streaming, err, cut; } msg_t;
static msg_t M[MAXMSG];
static int NM;
typedef enum { S_IDLE, S_LISTEN, S_THINK, S_REPLY, S_SPEAK } ai_state_t;
static ai_state_t ST;
static int s_req = -1;               /* 进行中的 chat 请求 */
static int s_gen_idx = -1;           /* 正在生成的消息 */
static char *s_raw;                  /* 原始流（含情绪标记） */
static size_t s_raw_len;
static bool s_gen_voice;
static int s_said;                   /* 已送去播报的位置 */
static char s_listen[160];
/* TTS 队列 */
static char *s_tts_q[8]; static int s_tts_n; static bool s_speaking;

/* 页面对象 */
static lv_obj_t *s_root, *s_right, *s_bot, *s_tag, *s_mic, *s_mic_l, *s_mic_ic, *s_play_ic, *s_wave, *s_bars[14];
static lv_timer_t *s_aik_timer, *s_wave_timer;
static bool s_visible;

/* ================= AIK：AI 页里的 Kobi ================= */
static bool aik_active; static float aik_t, aik_lt, aik_st, aik_rl; static lv_timer_t *aik_settle;
static void aik_tick(lv_timer_t *t)
{
    (void)t;
    if (!aik_active || !KOBI) return;
    aik_t += .05f;
    kobi_phys_t p = kobi_phys(KOBI);
    if (ST == S_LISTEN) { kobi_set_base(KOBI, "listen"); p.rot->t = 4; p.inflate->t = 1.03f; }
    else if (ST == S_THINK) {
        p.rot->t = sinf(aik_t * .9f) * 2; p.inflate->t = 1;
        if (!aik_lt || aik_t - aik_lt > 1.4f) {
            aik_lt = aik_t; kobi_look(KOBI, sinf(aik_t * .7f) * .8f, -.3f + cosf(aik_t * .5f) * .3f, 0, 1.1f);
            if (kui_rnd(0, 1) < .25f) kobi_blink(KOBI);
            if (kui_rnd(0, 1) < .4f) kobi_dent(KOBI, kui_rnd(0, 6.283f), .04f);
        }
    } else if (ST == S_SPEAK) {
        p.rot->t = sinf(aik_t * 2.2f) * 1.5f; p.inflate->t = 1;
        if (!aik_st || aik_t - aik_st > kui_rnd(.16f, .3f)) { aik_st = aik_t; p.sy->v += .9f; p.sx->v += -.4f; }   /* 音节 */
    } else if (ST == S_REPLY) {
        p.rot->t = 0; p.inflate->t = 1;
        if (!aik_rl || aik_t - aik_rl > 2.2f) { aik_rl = aik_t; kobi_look(KOBI, .6f, .1f, 1200, .4f); }
    } else { p.rot->t = 0; p.inflate->t = 1; if (aik_lt) { aik_lt = 0; kobi_look_off(KOBI, .6f); } }
}
void aik_enter(void)
{
    if (aik_active) return;
    aik_active = true;
    kobi_set_base(KOBI, "calm");
    if (!s_aik_timer) s_aik_timer = lv_timer_create(aik_tick, 50, NULL);
}
static void tts_stop_all(void);
void aik_leave(void)
{
    if (!aik_active) return;
    aik_active = false;
    kobi_phys_t p = kobi_phys(KOBI);
    p.rot->t = 0; p.inflate->t = 1;
    kobi_look_off(KOBI, .6f); kobi_set_base(KOBI, "calm");
    tts_stop_all();
}
static void settle_cb(lv_timer_t *t) { (void)t; aik_settle = NULL; if (aik_active) kobi_set_base(KOBI, "calm"); }
static void aik_emotion(const char *e)
{
    if (!aik_active || !e) return;
    static const char *ok[] = {"happy", "curious", "puzzled", "surprised", "aggrieved", "shy", NULL};
    for (int i = 0; ok[i]; i++) if (!strcmp(ok[i], e)) { kobi_emote(KOBI, e, 0); return; }
}
static void aik_settle_later(void)
{
    if (aik_settle) lv_timer_delete(aik_settle);
    aik_settle = lv_timer_create(settle_cb, (uint32_t)kui_rnd(2500, 4500), NULL);
    lv_timer_set_repeat_count(aik_settle, 1);
}

static void log_msg(bool ai, const char *t);
void ai_clear(void);
/* ================= 消息渲染 ================= */
static void render(void);
static void retry_cb(lv_event_t *e);
static msg_t *push(bool ai, const char *text)
{
    if (NM == MAXMSG) { free(M[0].text); memmove(M, M + 1, sizeof(msg_t) * (MAXMSG - 1)); NM--; if (s_gen_idx > 0) s_gen_idx--; }
    msg_t *m = &M[NM++];
    memset(m, 0, sizeof *m);
    m->ai = ai; m->text = strdup(text ? text : "");
    return m;
}

static void render(void)
{
    if (!s_right) return;
    bool stick = lv_obj_get_scroll_bottom(s_right) < 24;
    lv_obj_clean(s_right);
    for (int i = 0; i < NM; i++) {
        msg_t *m = &M[i];
        if (m->ai && !m->text[0] && !m->err) continue;
        if (!m->ai) {
            lv_obj_t *row = kui_obj(s_right);
            lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
            lv_obj_set_style_pad_top(row, 4, 0); lv_obj_set_style_pad_bottom(row, 8, 0);
            lv_obj_t *b = kui_obj(row);
            lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
            lv_obj_set_style_max_width(b, 176, 0);
            lv_obj_align(b, LV_ALIGN_TOP_RIGHT, 0, 0);
            lv_obj_set_style_bg_color(b, T.primary_c, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(b, 14, 0);
            lv_obj_set_style_pad_hor(b, 10, 0); lv_obj_set_style_pad_ver(b, 6, 0);
            lv_obj_t *l = kui_label(b, "", &kobi_font_r12, T.on_primary_c);
            kui_label_safe_text(l, m->text);
            lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
            lv_obj_set_style_max_width(l, 156, 0);
            lv_obj_set_width(l, LV_SIZE_CONTENT);
            lv_obj_set_style_text_line_space(l, 3, 0);
        } else {
            lv_obj_t *box = kui_obj(s_right);
            lv_obj_set_size(box, lv_pct(100), LV_SIZE_CONTENT);
            lv_obj_set_style_pad_top(box, 2, 0); lv_obj_set_style_pad_bottom(box, 10, 0);
            lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
            if (m->text[0]) {
                lv_obj_t *l = kui_label(box, "", F_BODY_L, T.on_surface);
                kui_label_safe_text(l, m->text);   /* 生僻字（GB2312 以外）显示为 □ */
                lv_obj_set_width(l, lv_pct(100));
                lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
                lv_obj_set_style_text_line_space(l, 6, 0);
                if (m->cut) lv_obj_set_style_text_opa(l, 184, 0);
            }
            if (m->streaming) {
                lv_obj_t *dot = kui_obj(box);
                lv_obj_set_size(dot, 6, 6); lv_obj_set_style_radius(dot, 3, 0);
                lv_obj_set_style_bg_color(dot, T.primary, 0); lv_obj_set_style_bg_opa(dot, 153, 0);
            }
            if (m->err) {
                lv_obj_t *er = kui_obj(box);
                lv_obj_set_size(er, lv_pct(100), LV_SIZE_CONTENT);
                lv_obj_set_flex_flow(er, LV_FLEX_FLOW_ROW);
                lv_obj_set_flex_align(er, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
                lv_obj_set_style_pad_column(er, 6, 0);
                lv_obj_t *el = kui_label(er, m->text[0] ? "网络错误" : "网络错误", F_BODY_S, T.error);
                (void)el;
                lv_obj_t *rb = kui_btn(er, NULL, "重试", BTN_TEXT, retry_cb, (void *)(intptr_t)i);
                lv_obj_set_height(rb, 28);
            }
        }
    }
    if (ST == S_LISTEN || (ST == S_THINK && s_listen[0])) {
        lv_obj_t *row = kui_obj(s_right);
        lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_style_pad_top(row, 4, 0); lv_obj_set_style_pad_bottom(row, 8, 0);
        lv_obj_t *b = kui_obj(row);
        lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_align(b, LV_ALIGN_TOP_RIGHT, 0, 0);
        lv_obj_set_style_bg_color(b, T.sc_high, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(b, 14, 0); lv_obj_set_style_pad_hor(b, 10, 0); lv_obj_set_style_pad_ver(b, 6, 0);
        kui_label(b, s_listen[0] ? s_listen : "正在听…", &kobi_font_r12, T.on_surface_var);
    }
    lv_obj_update_layout(s_right);
    if (stick) lv_obj_scroll_to_y(s_right, LV_COORD_MAX, LV_ANIM_OFF);
    if (s_play_ic) kui_icon_set(s_play_ic, s_speaking ? "pause" : "play", 20);
    if (s_tag) lv_label_set_text(s_tag, kobi_settings_ai_ready(&g_set) ? "" : "AI 未配置 · 请在设置 › AI 服务中填写");
}

/* ================= TTS ================= */
static hal_ai_cfg_t cfg_from_settings(void)
{
    hal_ai_cfg_t c; memset(&c, 0, sizeof c);
    kui_ai_cfg(&c);   /* 默认服务商（设置 › AI 服务 › 默认模型） */
    return c;
}
static bool voice_cfg(bool tts, hal_ai_cfg_t *c)
{
    kui_ai_load();
    return ai_voice_resolve(&g_ai, tts ? &g_ai.tts : &g_ai.stt, c->base, sizeof c->base, c->key, sizeof c->key, c->model, sizeof c->model);
}
static void next_speak(void);
static void tts_done(bool ok, const char *msg, void *ud) { (void)ok; (void)msg; (void)ud; s_speaking = false; next_speak(); }
static void next_speak(void)
{
    if (!s_tts_n) {
        s_speaking = false;
        if (ST == S_SPEAK) ST = s_req >= 0 ? S_REPLY : S_IDLE;
        render();
        return;
    }
    char *t = s_tts_q[0];
    memmove(s_tts_q, s_tts_q + 1, sizeof(char *) * (--s_tts_n));
    s_speaking = true; ST = S_SPEAK;
    render();
    hal_ai_cfg_t c;
    if (!voice_cfg(true, &c)) { free(t); s_speaking = false; tts_stop_all(); kui_toast("TTS 未配置"); render(); return; }
    hal_tts_async(&c, g_set.tts_voice, t, tts_done, NULL);
    free(t);
}
static void queue_speak(const char *text, int a, int b)
{
    if (b <= a || s_tts_n >= 8) return;
    char *t = (char *)malloc(b - a + 1);
    memcpy(t, text + a, b - a); t[b - a] = 0;
    s_tts_q[s_tts_n++] = t;
    if (!s_speaking) next_speak();
}
static void tts_stop_all(void)
{
    for (int i = 0; i < s_tts_n; i++) free(s_tts_q[i]);
    s_tts_n = 0;
    if (s_speaking) { s_speaking = false; hal_tts_stop(); }
    if (ST == S_SPEAK) ST = S_IDLE;
}

/* ================= Chat ================= */
static void on_visible_text(void)
{
    msg_t *m = &M[s_gen_idx];
    if (s_gen_voice && s_visible && g_ai.tts.stream) {   /* 流式合成：边生成边按句朗读；关闭时整段生成完再读 */
        int end;
        while ((end = ai_next_sentence_end(m->text, s_said)) > 0) { queue_speak(m->text, s_said, end); s_said = end; }
    }
}
static void chat_cb(const char *delta, bool done, const char *err, void *ud)
{
    (void)ud;
    if (s_gen_idx < 0 || s_gen_idx >= NM) return;
    msg_t *m = &M[s_gen_idx];
    if (delta && *delta) {
        size_t dl = strlen(delta);
        s_raw = (char *)realloc(s_raw, s_raw_len + dl + 1);
        memcpy(s_raw + s_raw_len, delta, dl + 1); s_raw_len += dl;
        const char *vis; bool pend;
        const char *emo = ai_strip_emo(s_raw, &vis, &pend);
        static bool emo_done;
        if (s_raw_len == dl) emo_done = false;
        if (emo && !emo_done) { emo_done = true; aik_emotion(emo); }
        free(m->text); m->text = strdup(pend ? "" : vis);
        if (ST == S_THINK) ST = S_REPLY;
        on_visible_text();
    }
    if (done) {
        s_req = -1;
        m->streaming = false;
        if (err) { m->err = true; }
        else log_msg(true, m->text);
        if (!err && s_gen_voice && s_visible && s_said < (int)strlen(m->text)) { queue_speak(m->text, s_said, (int)strlen(m->text)); s_said = (int)strlen(m->text); }
        if (ST != S_SPEAK) ST = S_IDLE;
        s_gen_idx = -1;
        aik_settle_later();
    }
    render();
}
static void cut_gen(void)
{
    if (s_req < 0 || s_gen_idx < 0) return;
    hal_ai_cancel(s_req);
    s_req = -1;
    msg_t *m = &M[s_gen_idx];
    m->streaming = false; m->cut = true;
    if (!m->text[0]) { free(m->text); m->text = strdup("…"); }
    s_gen_idx = -1;
}
/* ---------- 聊天记录持久化：每条完成的消息写入当前会话（/data/chats.json） ---------- */
static uint32_t s_sess;
static cl_session_t *cur_sess(bool create)
{
    kui_chats_load();
    cl_session_t *s = s_sess ? cl_find(&g_chats, s_sess) : NULL;
    if (!s && create) { s = cl_new_session(&g_chats, (int64_t)time(NULL)); if (s) s_sess = s->id; }
    return s;
}
static void log_msg(bool ai, const char *t)
{
    if (!t || !*t) return;
    cl_session_t *s = cur_sess(true);
    if (!s) return;
    cl_add(s, ai, t, (int64_t)time(NULL));
    kui_chats_save();
}
/* 打开 AI 页时：30 分钟内的上一段会话接着显示，否则开新会话 */
static void restore_session(void)
{
    if (NM) return;
    kui_chats_load();
    if (!g_chats.n) return;
    cl_session_t *s = g_chats.s[0];
    if ((int64_t)time(NULL) - s->ts > 30 * 60) { s_sess = 0; return; }
    s_sess = s->id;
    for (int i = 0; i < s->n && i < MAXMSG; i++) { msg_t *m = &M[NM++]; memset(m, 0, sizeof *m); m->ai = s->m[i].ai; m->text = strdup(s->m[i].text); }
}
void ai_session_deleted(uint32_t id) { if (id == s_sess) { ai_clear(); } }
int ai_msg_count(void) { return NM; }
const char *ai_msg_text(int i, bool *ai) { *ai = M[i].ai; return M[i].text; }
void ai_clear(void) { cut_gen(); for (int i = 0; i < NM; i++) free(M[i].text); NM = 0; s_gen_idx = -1; s_sess = 0; render(); }
extern void ltm_extract(const char *q);
static void ask(const char *q, bool voice)
{
    while (*q == ' ' || *q == '\n') q++;
    if (!*q) return;
    cut_gen();
    tts_stop_all();
    push(false, q);
    log_msg(false, q);
    ltm_extract(q);
    msg_t *m = push(true, "");
    m->streaming = true;
    s_gen_idx = NM - 1; s_gen_voice = voice; s_said = 0;
    free(s_raw); s_raw = NULL; s_raw_len = 0;
    if (!kobi_settings_ai_ready(&g_set)) {
        /* 无 Key：明确告知未配置，不伪造回复 */
        m->streaming = false;
        free(m->text); m->text = strdup("AI 服务未配置。请在「设置 › AI 服务 › 模型与 API」里填写 Base URL、API Key 和模型。");
        s_gen_idx = -1; ST = S_IDLE;
        if (aik_active) kobi_emote(KOBI, "aggrieved", 1800);
        render();
        return;
    }
    ST = S_THINK;
    const char *texts[13]; int roles[13]; int n = 0;
    for (int i = (NM - 1 > 12 ? NM - 1 - 12 : 0); i < NM - 1; i++) { texts[n] = M[i].text; roles[n] = M[i].ai; n++; }
    extern int ltm_list(const char **out, int max);
    const char *mem[20]; int nm = g_set.ltm_on ? ltm_list(mem, 20) : 0;
    char *msgs = ai_build_messages2(g_set.kobi_name, g_set.lang, mem, nm, texts, roles, n);
    hal_ai_cfg_t c = cfg_from_settings();
    s_req = hal_ai_chat_async(&c, msgs, chat_cb, NULL);
    free(msgs);
    render();
}
static void retry_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 1 || i >= NM) return;
    char *q = strdup(M[i - 1].text);
    for (int k = i - 1; k <= i; k++) free(M[k].text);
    memmove(&M[i - 1], &M[i + 1], sizeof(msg_t) * (NM - i - 1));
    NM -= 2;
    ask(q, false);
    free(q);
}

/* ================= 输入 ================= */
static void kb_done(const char *text, void *ud) { (void)ud; if (text && *text) ask(text, false); }
static void kb_cb(lv_event_t *e) { (void)e; kui_keyboard_open("输入问题", "", false, kb_done, NULL); }
static void play_cb(lv_event_t *e)
{
    (void)e;
    if (s_speaking) { tts_stop_all(); render(); return; }
    for (int i = NM - 1; i >= 0; i--) if (M[i].ai && M[i].text[0] && !M[i].err) {
        int len = (int)strlen(M[i].text), a = 0, end;
        while ((end = ai_next_sentence_end(M[i].text, a)) > 0) { queue_speak(M[i].text, a, end); a = end; }
        if (a < len) queue_speak(M[i].text, a, len);
        break;
    }
}

/* 按住说话：松开发送，上滑取消 */
static void ask(const char *q, bool voice);
static void stt_edit_done(const char *t, void *ud) { (void)ud; if (t && *t) ask(t, true); }
static struct { bool on, cancel; uint32_t t0; lv_point_t start; } REC;
static void stt_cb(const char *text, const char *err, void *ud)
{
    (void)ud;
    s_listen[0] = 0;
    if (err || !text || !*text) {
        ST = S_IDLE;
        kui_toast(err ? err : "没有听清，请再说一次");
        render();
        return;
    }
    if (!g_ai.stt.stream) { ST = S_IDLE; render(); kui_keyboard_open("确认识别结果", text, false, stt_edit_done, NULL); return; }   /* 实时识别关闭：先确认再发送 */
    ask(text, true);
}
static void wave_tick(lv_timer_t *t)
{
    (void)t;
    if (!REC.on || !s_wave) return;
    float lv = hal_rec_level();
    uint32_t now = lv_tick_get();
    for (int i = 0; i < 14; i++) {
        float h = 5 + fabsf(sinf(now / 160.f + i * .8f)) * 16 * (.35f + .65f * lv) * kui_rnd(.6f, 1);
        lv_obj_set_height(s_bars[i], (int32_t)h);
    }
    lv_obj_set_style_opa(s_wave, REC.cancel ? 0 : 255, 0);
}
static void mic_ev(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
    if (c == LV_EVENT_PRESSED) {
        tts_stop_all();
        REC.on = true; REC.cancel = false; REC.t0 = lv_tick_get(); REC.start = p;
        ST = S_LISTEN; s_listen[0] = 0;
        lv_obj_set_style_radius(s_mic, 12, 0);
        lv_obj_add_flag(s_mic_ic, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_wave, LV_OBJ_FLAG_HIDDEN);
        if (!hal_rec_start()) kui_toast("麦克风不可用");
        render();
    } else if (c == LV_EVENT_PRESSING && REC.on) {
        bool cc = (p.y - REC.start.y) < -46;
        if (cc != REC.cancel) {
            REC.cancel = cc;
            lv_obj_set_style_bg_color(s_mic, cc ? T.error : T.primary, 0);
            lv_label_set_text(s_mic_l, cc ? "松开取消" : "");
        }
    } else if ((c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) && REC.on) {
        REC.on = false;
        uint32_t held = lv_tick_get() - REC.t0;
        lv_obj_set_style_bg_color(s_mic, T.primary, 0);
        lv_obj_set_style_radius(s_mic, 19, 0);
        lv_label_set_text(s_mic_l, "");
        lv_obj_remove_flag(s_mic_ic, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_wave, LV_OBJ_FLAG_HIDDEN);
        if (REC.cancel || held < 350) { hal_rec_cancel(); ST = s_req >= 0 ? S_REPLY : S_IDLE; render(); return; }
        hal_rec_stop();
        if (!kobi_settings_ai_ready(&g_set)) { ST = S_IDLE; ask("（语音）", true); return; }
        ST = S_THINK;
        snprintf(s_listen, sizeof s_listen, "识别中…");
        render();
        hal_ai_cfg_t cfg;
        if (!voice_cfg(false, &cfg)) { s_listen[0] = 0; ST = S_IDLE; kui_toast("STT 未配置：设置 › AI 服务 › 语音服务"); render(); return; }
        hal_stt_async(&cfg, stt_cb, NULL);
    }
}

/* 桌面 → AI 跟手进度 */
void ai_apply_progress(float p)
{
    if (!s_root) return;
    /* 原型整页 opacity → 固件只给三块内容各自设 opa（LVGL 9 的 opa 不生成离屏图层），背景透明处不参与混合 */
    lv_opa_t o = (lv_opa_t)(LV_CLAMP(0.f, p * 1.3f, 1.f) * 255);
    for (uint32_t i = 0; i < lv_obj_get_child_count(s_root); i++) lv_obj_set_style_opa(lv_obj_get_child(s_root, (int32_t)i), o, 0);
    if (s_right) lv_obj_set_style_translate_x(s_right, (int32_t)((1 - p) * 48), 0);
    if (s_bot) lv_obj_set_style_translate_y(s_bot, (int32_t)((1 - p) * 30), 0);
}

static void back_cb(lv_event_t *e) { (void)e; nav_back(); }
static void create(lv_obj_t *root, void *param)
{
    (void)param;
    s_root = root; s_visible = true;
    lv_obj_t *bk = kui_ibtn(root, "back", 22, IB_PLAIN, back_cb, NULL);
    lv_obj_set_pos(bk, 4, 4);
    s_tag = kui_label(root, "", &kobi_font_r11, T.on_surface_var);
    lv_obj_set_style_text_opa(s_tag, 178, 0);
    lv_obj_set_width(s_tag, 104);
    lv_label_set_long_mode(s_tag, LV_LABEL_LONG_WRAP);
    lv_obj_align(s_tag, LV_ALIGN_BOTTOM_LEFT, 12, -52);
    s_right = lv_obj_create(root);
    lv_obj_remove_style_all(s_right);
    lv_obj_set_pos(s_right, 116, 0);
    lv_obj_set_size(s_right, 320 - 116, 240 - 48);
    lv_obj_set_style_pad_top(s_right, 10, 0); lv_obj_set_style_pad_bottom(s_right, 10, 0);
    lv_obj_set_style_pad_left(s_right, 4, 0); lv_obj_set_style_pad_right(s_right, 12, 0);
    lv_obj_set_flex_flow(s_right, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_right, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_right, LV_SCROLLBAR_MODE_OFF);
    s_bot = kui_obj(root);
    lv_obj_set_size(s_bot, 320 - 16, 38);
    lv_obj_set_pos(s_bot, 8, 240 - 6 - 38);
    lv_obj_set_flex_flow(s_bot, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_bot, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_bot, 8, 0);
    kui_ibtn(s_bot, "keyboard", 20, IB_TONAL, kb_cb, NULL);
    s_mic = kui_obj(s_bot);
    lv_obj_add_flag(s_mic, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_height(s_mic, 38); lv_obj_set_flex_grow(s_mic, 1);
    lv_obj_set_style_radius(s_mic, 19, 0);
    lv_obj_set_style_bg_color(s_mic, T.primary, 0); lv_obj_set_style_bg_opa(s_mic, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(s_mic, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_mic, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_mic, 6, 0);
    s_mic_ic = kui_icon(s_mic, "mic", 20, T.on_primary);
    s_mic_l = kui_label(s_mic, "", F_LABEL, T.on_primary);
    s_wave = kui_obj(s_mic);
    lv_obj_add_flag(s_wave, LV_OBJ_FLAG_IGNORE_LAYOUT | LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_size(s_wave, lv_pct(100), 38);
    lv_obj_set_flex_flow(s_wave, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_wave, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_wave, 3, 0);
    for (int i = 0; i < 14; i++) {
        s_bars[i] = kui_obj(s_wave);
        lv_obj_set_size(s_bars[i], 3, 6); lv_obj_set_style_radius(s_bars[i], 2, 0);
        lv_obj_set_style_bg_color(s_bars[i], T.on_primary, 0); lv_obj_set_style_bg_opa(s_bars[i], 191, 0);
    }
    lv_obj_add_event_cb(s_mic, mic_ev, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_mic, mic_ev, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_mic, mic_ev, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_mic, mic_ev, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_flag(s_mic, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_t *pb = kui_ibtn(s_bot, "play", 20, IB_TONAL, play_cb, NULL);
    s_play_ic = lv_obj_get_child(pb, 0);
    if (!s_wave_timer) s_wave_timer = lv_timer_create(wave_tick, 90, NULL);
    restore_session();
    render();
}
static void destroy(void)
{
    s_visible = false;
    if (REC.on) { hal_rec_cancel(); REC.on = false; }
    if (ST == S_LISTEN) ST = S_IDLE;
    tts_stop_all();
    s_root = s_right = s_bot = s_tag = s_mic = s_mic_l = s_mic_ic = s_play_ic = s_wave = NULL;
}
const kui_page_def_t PAGE_AI = {"ai", create, destroy, true};
