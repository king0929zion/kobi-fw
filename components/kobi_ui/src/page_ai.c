/* AI 对话（原型 src/ai.js）：左 Kobi、右滚动文字、底部键盘 / 按住说话 / 播放。
 * 真实请求 OpenAI 兼容 API；未配置时显示「未配置」，不伪造回复。 */
#include "kui.h"
#include "kobi_voice.h"
#include "kprov.h"
#include "ktools.h"
#include "cJSON.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>

#define MAXMSG 40
typedef struct { bool ai; char *text; bool streaming, cut, thinking; int err; int verr; } msg_t;   /* err: ai_err_t（0 无）；verr：r4 语音错误 kv_err_t */
static msg_t M[MAXMSG];
static int NM;
typedef enum { S_IDLE, S_LISTEN, S_THINK, S_REPLY, S_SPEAK } ai_state_t;
static ai_state_t ST;
static int s_req = -1;               /* 进行中：1，空闲：-1 */
static uint32_t s_hreq;              /* HAL 请求序号（取消用） */
static uint32_t s_seq;               /* 08：本页请求代次，回调 ud 带上；不等于当前代次的迟到回调一律丢弃 */
static int s_gen_idx = -1;           /* 正在生成的消息 */
static char *s_raw;                  /* 原始流（含情绪标记） */
static size_t s_raw_len;
static bool s_gen_voice;
                   /* 已送去播报的位置 */
static char s_listen[160];
/* 12：TTS 队列（按成功入队位置续读；停止时代次 +1 使旧回调失效） */
static bool s_speaking;
static lv_obj_t *s_partial, *s_interrupt;
static lv_obj_t *s_live;             /* 06：正在生成的那条回复的文字标签，增量只更新它 */
static lv_timer_t *s_flush;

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
    else lv_timer_resume(s_aik_timer);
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
    { extern void kapi_dev_after_chat(void); kapi_dev_after_chat(); }   /* r4.0：长对话结束后自动提炼星星（进入待审核） */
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

static void log_msg(bool ai, const char *t, bool cut);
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
    s_partial = s_live = NULL;
    bool stick = !lv_obj_is_scrolling(s_right) && lv_obj_get_scroll_bottom(s_right) < 24;
    int old_y = lv_obj_get_scroll_y(s_right);
    lv_obj_clean(s_right);
    for (int i = 0; i < NM; i++) {
        msg_t *m = &M[i];
        if (m->ai && !m->text[0] && !m->err && !m->verr && !m->streaming) continue;   /* r4：语音错误气泡（verr）没有文字也要显示「错误 · 原因」 */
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
            lv_obj_t *l = kui_label(b, "", kui_font_bubble(), T.on_primary_c);   /* r4.0 字号设置（m 档 = r12，与 r3 相同） */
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
            if (m->text[0] || m->streaming) {
                lv_obj_t *l = kui_label(box, "", kui_font_body(), T.on_surface);   /* r4.0 字号设置 */
                kui_label_safe_text(l, m->text[0] ? m->text : (m->thinking ? "思考中…" : ""));   /* 生僻字显示为 □，常见 emoji 给出文字替代 */
                lv_obj_set_width(l, lv_pct(100));
                lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
                lv_obj_set_style_text_line_space(l, 6, 0);
                if (m->cut) lv_obj_set_style_text_opa(l, 184, 0);
                if (m->streaming && i == s_gen_idx) s_live = l;
            }
            if (m->streaming) {
                lv_obj_t *dot = kui_obj(box);
                lv_obj_set_size(dot, 6, 6); lv_obj_set_style_radius(dot, 3, 0);
                lv_obj_set_style_bg_color(dot, T.primary, 0); lv_obj_set_style_bg_opa(dot, 153, 0);
            }
            if (m->verr) {   /* r4：语音对话错误只显示「未配置」或「错误」+ 一句原因，不伪造回复 */
                char t[160];
                extern void ai_voice_err_text(int err, char *out, size_t cap);
                ai_voice_err_text(m->verr, t, sizeof t);
                lv_obj_t *el = kui_label(box, t, F_BODY_S, T.error);
                lv_obj_set_width(el, lv_pct(100)); lv_label_set_long_mode(el, LV_LABEL_LONG_WRAP);
            } else if (m->err || (m->cut && i == NM - 1)) {
                /* 07：区分凭据 / 限额 / 超时 / 断网…，各给一句可执行的提示；第 3 节：中断明确标「中断」 */
                ai_err_t ek = m->err ? (ai_err_t)m->err : AE_CUT;
                lv_obj_t *er = kui_obj(box);
                lv_obj_set_size(er, lv_pct(100), LV_SIZE_CONTENT);
                lv_obj_set_flex_flow(er, LV_FLEX_FLOW_ROW);
                lv_obj_set_flex_align(er, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
                lv_obj_set_style_pad_column(er, 6, 0);
                char t[96]; snprintf(t, sizeof t, "%s · %s", ek == AE_CUT ? "中断" : ai_err_text(ek), ai_err_hint(ek));
                lv_obj_t *el = kui_label(er, t, F_BODY_S, T.error);
                lv_obj_set_flex_grow(el, 1); lv_label_set_long_mode(el, LV_LABEL_LONG_WRAP);
                lv_obj_t *rb = kui_btn(er, NULL, "重试", BTN_TEXT, retry_cb, (void *)(intptr_t)i);
                lv_obj_set_height(rb, 28);
            } else if (m->cut) {
                lv_obj_t *cl = kui_label(box, "中断", &kobi_font_r11, T.on_surface_var); (void)cl;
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
        s_partial = kui_label(b, s_listen[0] ? s_listen : "正在听…", &kobi_font_r12, T.on_surface_var);
    }
    lv_obj_update_layout(s_right);
    lv_obj_scroll_to_y(s_right, stick ? LV_COORD_MAX : old_y, LV_ANIM_OFF);
    if (s_play_ic) kui_icon_set(s_play_ic, s_speaking ? "pause" : "play", 20);
    if (s_tag) {
        extern const char *ai_voice_hint(void);
        const char *vh = ai_voice_hint();
        lv_label_set_text(s_tag, vh ? vh : kobi_settings_ai_ready(&g_set) ? "" : "AI 未配置 · 请在设置 › AI 服务中填写");
    }
}
/* 06：流式增量合并刷新 —— 只改当前气泡文字（约 80 ms 一次），不重建 40 条历史；用户上翻时不抢滚动位置 */
static void flush_cb(lv_timer_t *t)
{
    (void)t; s_flush = NULL;
    if (s_gen_idx < 0 || s_gen_idx >= NM) return;
    if (!s_live) { render(); return; }
    bool stick = !lv_obj_is_scrolling(s_right) && lv_obj_get_scroll_bottom(s_right) < 24;
    msg_t *m = &M[s_gen_idx];
    kui_label_safe_text(s_live, m->text[0] ? m->text : (m->thinking ? "思考中…" : ""));
    if (stick) { lv_obj_update_layout(s_right); lv_obj_scroll_to_y(s_right, LV_COORD_MAX, LV_ANIM_OFF); }
}
static void live_update(void)
{
    if (!s_live) { render(); return; }
    if (!s_flush) { s_flush = lv_timer_create(flush_cb, 80, NULL); lv_timer_set_repeat_count(s_flush, 1); }
}

/* ================= TTS ================= */
static bool voice_cfg(bool tts, hal_ai_cfg_t *c)
{
    kui_ai_load();
    return ai_voice_resolve(&g_ai, tts ? &g_ai.tts : &g_ai.stt, c->base, sizeof c->base, c->key, sizeof c->key, c->model, sizeof c->model);
}
extern kv_err_t kvui_say(const char *text);
static void tts_stop_all(void)
{
    if (s_speaking) kv_interrupt();
    s_speaking = false;
    if (ST == S_SPEAK) ST = S_IDLE;
}
static void read_reply(const char *text)
{
    if (!text || !*text) return;
    if (!g_set.volume) { kui_toast("设备已静音"); return; }
    if (kv_busy()) { kui_toast("语音通道忙"); return; }
    kv_err_t err = kvui_say(text);
    if (err) { kui_toast(err == KV_E_NOCFG ? "请配置语音合成 Key" : kv_err_reason(err)); return; }
    s_speaking = true; ST = S_SPEAK;
    if (s_play_ic) kui_icon_set(s_play_ic,"pause",20);
}
/* ================= r4.2 文字聊天的工具循环 =================
 * 每轮：hal_llm_async（kprov：OpenAI 兼容 / Anthropic / Gemini，带 ktools 工具表）→ 流式正文照常显示；
 * 本轮结束前 UI 线程收到解析结果（tools_cb）：有工具调用 → 逐个 ktools_call（校验、权限、破坏性先机身确认）→ 结果追加进 messages → 下一轮；
 * 模型不支持 tools（400 提到 tools/function）→ 该服务商记 toolsFb，改用文本降级协议（系统提示附工具说明，回复里一行 <<tool 名称 {JSON}>>）。
 * 最多 4 轮；用户打断 / 离开 / 新问题 → 代次 +1，迟到的回调全部丢弃。 */
#define AI_TOOL_ROUNDS 4
static char *s_tmsgs;            /* 本轮发出的 messages（OpenAI 格式） */
static char *s_tnext;            /* 工具执行后要发的下一轮 messages；非空 = done 时续一轮而不是结束 */
static int s_tround;
static bool s_tfb;               /* 本问题走文本降级 */
static bool s_tredo_fb;          /* 本轮因模型不支持 tools 失败：done 时改降级重发 */
static int s_tcalls;             /* 本问题已执行的工具次数（显示「已执行 N 个操作」） */
static void tl_reset(void) { free(s_tmsgs); s_tmsgs = NULL; free(s_tnext); s_tnext = NULL; s_tround = 0; s_tfb = false; s_tredo_fb = false; s_tcalls = 0; }
static ai_prov_t *tl_prov(void)
{
    kui_ai_load();
    const ai_prov_t *d = ai_cfg_default(&g_ai);
    return (ai_prov_t *)d;
}
static bool tl_tools_on(const ai_prov_t *p) { return ktools_enabled() && p && p->tools != 2; }
/* 降级：把工具说明拼到 system 消息末尾 */
static char *tl_with_fb_prompt(const char *msgs)
{
    cJSON *a = cJSON_Parse(msgs); char *fp = ktools_fallback_prompt();
    cJSON *s0 = cJSON_GetArrayItem(a, 0); cJSON *c = cJSON_GetObjectItemCaseSensitive(s0, "content");
    char *r = NULL;
    if (fp && cJSON_IsString(c) && !strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s0, "role")), "system")) {
        size_t n = strlen(c->valuestring) + strlen(fp) + 4; char *x = malloc(n);
        if (x) { snprintf(x, n, "%s\n\n%s", c->valuestring, fp); cJSON_SetValuestring(c, x); free(x); }
        r = cJSON_PrintUnformatted(a);
    }
    cJSON_Delete(a); free(fp);
    return r ? r : strdup(msgs);
}
static void chat_cb(const char *delta, bool done, int err, void *ud);
static void tools_cb(kp_stream_t *ks, int st, const char *eb, void *ud);
static void tl_send(void)
{
    ai_prov_t *p = tl_prov();
    if (!p) { s_req = -1; return; }
    char *tools = (!s_tfb && tl_tools_on(p)) ? ktools_openai_json() : NULL;
    s_req = 1;
    s_hreq = hal_llm_async(p, s_tmsgs, tools, g_set.max_tokens, false, chat_cb, tools_cb, (void *)(uintptr_t)s_seq);
    free(tools);
}
/* 执行一个工具，返回给模型的结果 JSON（malloc） */
static char *tl_exec(const char *name, const char *args)
{
    char *r = NULL, id[16] = "";
    kt_status_t st = ktools_call(KT_BY_AI, name, args && *args ? args : "{}", &r, id);
    s_tcalls++;
    if (st == KT_AWAIT) { free(r); return strdup("{\"ok\":false,\"status\":\"awaiting_confirm\",\"message\":\"已在 Kobi 屏幕上弹出确认框，用户点确认后才会执行。请告诉用户去屏幕上确认，不要说已经完成。\"}"); }
    return r ? r : strdup("{\"ok\":false,\"error\":\"internal\"}");
}
static void tools_cb(kp_stream_t *ks, int st, const char *eb, void *ud)
{
    if ((uint32_t)(uintptr_t)ud != s_seq || s_gen_idx < 0) { if (ks) { kp_stream_free(ks); free(ks); } return; }
    ai_prov_t *p = tl_prov();
    if (!s_tcalls && st >= 400 && eb && !s_tfb && kp_tools_unsupported(st, eb) && p && p->tools == 0) {   /* auto：模型不支持 → 记住，改降级 */
        p->tools_fb = 1; kui_ai_save(); s_tredo_fb = true;
    } else if (ks && ks->n_tc > 0 && s_tround + 1 < AI_TOOL_ROUNDS) {
        char *res[KP_TC_MAX] = {0};
        for (int i = 0; i < ks->n_tc; i++) res[i] = tl_exec(ks->tc[i].name, ks->tc[i].args);
        free(s_tnext); s_tnext = kp_msgs_add_tools(s_tmsgs, ks, (const char *const *)res);
        for (int i = 0; i < ks->n_tc; i++) free(res[i]);
    }
    if (ks) { kp_stream_free(ks); free(ks); }
}
/* 降级协议：本轮正文里有一行 <<tool …>> → 从显示里去掉，执行，结果作为 user 消息回填 */
static bool tl_fallback_step(void)
{
    if (!s_tfb || !s_raw || s_tround + 1 >= AI_TOOL_ROUNDS) return false;
    char name[48]; char *args = NULL; size_t a, b;
    if (!ktools_fallback_parse(s_raw, name, sizeof name, &args, &a, &b)) return false;
    char *said = strndup(s_raw, a);
    memmove(s_raw + a, s_raw + b, strlen(s_raw + b) + 1); s_raw_len = strlen(s_raw);
    char *r = tl_exec(name, args); free(args);
    char line[1400]; snprintf(line, sizeof line, "工具 %s 的结果：%s", name, r); free(r);
    char *m1 = kp_msgs_add_text(s_tmsgs, "assistant", said[0] ? said : "(调用工具)"); free(said);
    char *m2 = m1 ? kp_msgs_add_text(m1, "user", line) : NULL; free(m1);
    if (!m2) return false;
    free(s_tnext); s_tnext = m2;
    return true;
}
static void chat_cb(const char *delta, bool done, int err, void *ud)
{
    if ((uint32_t)(uintptr_t)ud != s_seq) return;   /* 旧请求的迟到回调：不改新回答 */
    if (s_gen_idx < 0 || s_gen_idx >= NM) return;
    msg_t *m = &M[s_gen_idx];
    if (!done && err == HAL_CHAT_THINKING) { m->thinking = true; live_update(); return; }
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
        if (s_tfb && m->text) { char *c = strstr(m->text, "<<"); if (c) *c = 0; }   /* 降级协议的工具行不显示、不朗读 */
        if (ST == S_THINK) ST = S_REPLY;

        live_update();
    }
    if (done) {
        /* r4.2：工具循环——本轮以工具调用结束（或降级行）→ 带结果续一轮；模型不支持 tools → 降级重发 */
        if (s_tredo_fb) { s_tredo_fb = false; s_tfb = true; char *x = tl_with_fb_prompt(s_tmsgs); free(s_tmsgs); s_tmsgs = x; tl_send(); return; }
        if (!err && (s_tnext || tl_fallback_step())) {
            free(s_tmsgs); s_tmsgs = s_tnext; s_tnext = NULL; s_tround++;
            if (s_raw) { const char *vis; bool pend; ai_strip_emo(s_raw, &vis, &pend); free(m->text); m->text = strdup(pend ? "" : vis); }
            m->thinking = true; live_update();
            tl_send();
            return;
        }
        free(s_tnext); s_tnext = NULL;
        s_req = -1;
        m->streaming = false; m->thinking = false;
        if (!err && !m->text[0] && s_tcalls) { free(m->text); m->text = strdup("工具已返回，但模型没有给出后续回复。"); }
        if (err == AE_CUT && m->text[0]) { m->cut = true; log_msg(true, m->text, true); }      /* 中断：保留文字并标「中断」，不当成功 */
        else if (err) m->err = err;
        else { log_msg(true, m->text, false); extern void r43_after_reply(void); r43_after_reply(); }   /* r4.3：回复完成后按需后台摘要 */
        if (!err && s_gen_voice && s_visible) { read_reply(m->text); }
        if (ST != S_SPEAK) ST = S_IDLE;
        s_gen_idx = -1;
        if (s_flush) { lv_timer_delete(s_flush); s_flush = NULL; }
        aik_settle_later();
        render();
    }
}
static void cut_gen(void)
{
    if (s_req < 0 || s_gen_idx < 0) return;
    hal_ai_cancel(s_hreq);
    s_seq++;                       /* 使旧回调失效 */
    free(s_tnext); s_tnext = NULL; s_tredo_fb = false;
    s_req = -1;
    msg_t *m = &M[s_gen_idx];
    m->streaming = false; m->cut = true; m->thinking = false;
    if (!m->text[0]) { free(m->text); m->text = strdup("…"); }
    else log_msg(true, m->text, true);
    s_gen_idx = -1;
}
/* ---------- 聊天记录持久化（r3：按会话文件写入，只写当前会话） ---------- */
static uint32_t s_sess;
static cl_session_t *cur_sess(bool create)
{
    kui_chats_load();
    cl_session_t *s = s_sess ? cl_find(&g_chats, s_sess) : NULL;
    if (s && !kui_chat_sess_load(s)) { s_sess = 0; s = NULL; }   /* 原会话读不出来：开新会话，绝不覆盖 */
    if (!s && create) { s = cl_new_session(&g_chats, (int64_t)time(NULL)); if (s) { s->loaded = true; s_sess = s->id; } }
    return s;
}
static void log_msg(bool ai, const char *t, bool cut)
{
    if (!t || !*t) return;
    cl_session_t *s = cur_sess(true);
    if (!s) return;
    cl_add(s, ai, t, (int64_t)time(NULL));
    s->m[s->n - 1].cut = cut;
    kui_chat_sess_save(s);
}
/* 重试：去掉存档里最后一条（失败 / 中断的）回复，不再重复记问题 */
static void unlog_last_ai(void)
{
    cl_session_t *s = cur_sess(false);
    if (!s || !s->n || !s->m[s->n - 1].ai) return;
    free(s->m[s->n - 1].text); s->n--; s->cnt = s->n;
    kui_chat_sess_save(s);
}
/* 打开 AI 页时：30 分钟内的上一段会话接着显示（取最新 40 条），否则开新会话 */
static void restore_session(void)
{
    if (NM) return;
    kui_chats_load();
    if (!g_chats.n) return;
    cl_session_t *s = g_chats.s[0];
    if ((int64_t)time(NULL) - s->ts > 30 * 60) { s_sess = 0; return; }
    if (!kui_chat_sess_load(s)) { s_sess = 0; return; }
    s_sess = s->id;
    for (int i = cl_restore_from(s->n, MAXMSG); i < s->n; i++) { msg_t *m = &M[NM++]; memset(m, 0, sizeof *m); m->ai = s->m[i].ai; m->cut = s->m[i].cut; m->text = strdup(s->m[i].text); }
}
cl_session_t *ai_cur_sess(void) { cl_session_t *s = s_sess ? cl_find(&g_chats, s_sess) : NULL; return s && s->loaded ? s : NULL; }   /* r4.3 */
void ai_session_deleted(uint32_t id) { if (id == s_sess) { ai_clear(); } }
int ai_msg_count(void) { return NM; }
const char *ai_msg_text(int i, bool *ai) { *ai = M[i].ai; return M[i].text; }
void ai_clear(void) { cut_gen(); for (int i = 0; i < NM; i++) free(M[i].text); NM = 0; s_gen_idx = -1; s_sess = 0; render(); }
extern void ltm_extract(const char *q);
static void ask2(const char *q, bool voice, bool retry)
{
    while (*q == ' ' || *q == '\n') q++;
    if (!*q) return;
    cut_gen();
    tts_stop_all();
    push(false, q);
    if (!retry) { log_msg(false, q, false); ltm_extract(q); }
    msg_t *m = push(true, "");
    m->streaming = true;
    s_gen_idx = NM - 1; s_gen_voice = voice;
    free(s_raw); s_raw = NULL; s_raw_len = 0;
    if (!kobi_settings_ai_ready(&g_set)) {
        m->streaming = false;
        free(m->text); m->text = strdup("AI 服务未配置。请在「设置 › AI 服务 › 模型与 API」里填写 Base URL、API Key 和模型，或用「手机配网」在手机上填写。");
        s_gen_idx = -1; ST = S_IDLE;
        if (aik_active) kobi_emote(KOBI, "aggrieved", 1800);
        render();
        return;
    }
    ST = S_THINK;
    const char *texts[MAXMSG]; int roles[MAXMSG]; int n = 0;
    for (int i = 0; i < NM - 1; i++) { if (M[i].err) continue; texts[n] = M[i].text; roles[n] = M[i].ai; n++; }
    extern char *r43_build_msgs(const char *const *texts, const int *roles, int n);
    char *msgs = r43_build_msgs(texts, roles, n);   /* r4.3：人设与称呼 + 本地记忆 + 召回的星星 + 会话摘要 + 按预算的最近消息（关闭记忆时不带任何条目） */
    if (!msgs) msgs = strdup("[]");
    { extern void r43_mood_event(int ev); r43_mood_event(1); }   /* 和 Kobi 聊天 → 情绪（KM_EV_CHAT） */
    /* r4.2：经供应商层 + 工具循环（见 tl_*） */
    tl_reset(); ++s_seq;
    ai_prov_t *pv = tl_prov();
    s_tfb = pv && tl_tools_on(pv) && pv->tools_fb;   /* 已知该模型不支持原生 tools：直接走降级 */
    s_tmsgs = s_tfb ? tl_with_fb_prompt(msgs) : strdup(msgs);
    free(msgs);
    tl_send();
    render();
}
static void ask(const char *q, bool voice) { ask2(q, voice, false); }
static void retry_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 1 || i >= NM || M[i - 1].ai) return;
    if (M[i].cut) unlog_last_ai();   /* 中断的半句已落盘：重试前撤掉 */
    char *q = strdup(M[i - 1].text);
    for (int k = i - 1; k <= i; k++) free(M[k].text);
    memmove(&M[i - 1], &M[i + 1], sizeof(msg_t) * (NM - i - 1));
    NM -= 2;
    ask2(q, false, true);   /* 问题已经在历史里，不再重复记录 */
    free(q);
}


/* ================= r4 语音对话（kobi_voice 事件 → 本页消息与 Kobi 表情） =================
 * 点左侧 Kobi：开始免提对话（本地 VAD 判断说完），说话/思考中再点 = 打断；按住麦克风 = 按住说话。
 * 字幕写进当前会话（与文字聊天同一份会话存档）。C5 无 AEC：Kobi 说话时不读麦克风，只能点屏或按键打断。 */
extern bool kvui_ready(void);
extern bool kvui_available(void);
extern kv_err_t kvui_start(bool ptt);
static bool s_vptt;               /* 本次是按住说话 */
static struct { bool on, cancel; uint32_t t0; lv_point_t start; } REC;
static float s_vlevel;
static int s_vuser = -1;          /* 实时模式：用户话语占位气泡下标 */
static const kui_page_def_t *s_vpage;   /* 函数调用要打开的页面：本轮回答结束后再打开 */
static bool s_vrebuild;           /* 工具切换深浅色：页面重建时不结束会话 */
static kv_state_t s_vst;
const char *ai_voice_hint(void)
{
    static char buf[64];
    int l = g_set.ui_lang;
    switch (s_vst) {
    case KV_ST_CONNECTING: case KV_ST_LISTENING: return kv_str(KS_LISTENING, l);
    case KV_ST_THINKING: return kv_str(KS_THINKING, l);
    case KV_ST_SPEAKING: return kv_str(KS_SPEAKING, l);
    case KV_ST_ERROR: return kv_str(KS_ERROR, l);
    default: break;
    }
    /* 空闲：AI 已配置但语音（百炼 Key / 默认对话服务）没配好 → 只显示「语音对话 · 未配置」，不做任何假回复 */
    if (kobi_settings_ai_ready(&g_set) && !(kvui_available() && kvui_ready())) {
        snprintf(buf, sizeof buf, "%s · %s", kv_str(KS_TITLE, l), kv_str(KS_NOCFG, l));
        return buf;
    }
    return NULL;
}
char *ai_voice_build_msgs(const char *q)
{
    const char *texts[MAXMSG + 1]; int roles[MAXMSG + 1]; int n = 0;
    for (int i = 0; i < NM; i++) {
        if (M[i].err || M[i].verr || !M[i].text[0]) continue;
        if (M[i].ai && M[i].streaming) continue;          /* 正在生成的空回复 */
        if (!M[i].ai && i == NM - 1 && !strcmp(M[i].text, q)) continue;   /* 本句已经入列：下面统一加 */
        if (!M[i].ai && i == NM - 2 && M[i + 1].ai && M[i + 1].streaming && !strcmp(M[i].text, q)) continue;
        texts[n] = M[i].text; roles[n] = M[i].ai; n++;
    }
    texts[n] = q; roles[n] = 0; n++;
    extern char *r43_build_msgs(const char *const *texts, const int *roles, int n);
    return r43_build_msgs(texts, roles, n);   /* r4.3：与文字聊天同一套组装 */
}
void ai_voice_defer_page(const kui_page_def_t *pg) { s_vpage = pg; }
void ai_voice_theme_change(bool dark) { s_vrebuild = true; kui_set_theme(dark); s_vrebuild = false; }
static void v_ai_msg(void)
{
    if (s_gen_idx >= 0 && s_gen_idx < NM && M[s_gen_idx].streaming) return;
    msg_t *m = push(true, ""); m->streaming = true; m->thinking = true;
    s_gen_idx = NM - 1; s_raw_len = 0;
}
static void v_open_pending(void *p)
{
    (void)p;
    const kui_page_def_t *pg = s_vpage; s_vpage = NULL;
    if (pg) nav_go(pg, NULL, VIA_SUB);
}
void ai_voice_event(const kv_event_t *e)
{
    switch (e->type) {
    case KV_EV_READ_DONE:
        if (s_speaking) {
            s_speaking = false;
            if (ST == S_SPEAK) ST = S_IDLE;
            if (s_play_ic) kui_icon_set(s_play_ic,"play",20);
            if (s_visible && e->err) kui_toast(kv_err_reason(e->err));
        }
        return;
    case KV_EV_STATE:
        s_vst = e->state;
        if (s_visible && s_wave && !s_vptt && !REC.on) {
            bool listen=e->state==KV_ST_LISTENING;
            lv_obj_set_flag(s_wave,LV_OBJ_FLAG_HIDDEN,!listen);
            lv_obj_set_flag(s_mic_ic,LV_OBJ_FLAG_HIDDEN,listen);
            if (listen) { s_vlevel=0; lv_obj_set_style_opa(s_wave,LV_OPA_COVER,0); }
        }
        if (e->state == KV_ST_LISTENING || e->state == KV_ST_CONNECTING) { ST = S_LISTEN; if (e->state == KV_ST_LISTENING) s_listen[0] = 0; }
        else if (e->state == KV_ST_THINKING) ST = S_THINK;
        else if (e->state == KV_ST_SPEAKING) ST = S_SPEAK;
        else if (e->state == KV_ST_IDLE || e->state == KV_ST_ERROR) {
            if (e->state == KV_ST_IDLE) s_vst = KV_ST_IDLE;
            ST = S_IDLE; s_listen[0] = 0; s_vuser = -1;
            if (s_gen_idx >= 0 && s_gen_idx < NM && M[s_gen_idx].streaming && !M[s_gen_idx].text[0]) {   /* 没有回答的空气泡 */
                free(M[s_gen_idx].text); memmove(&M[s_gen_idx], &M[s_gen_idx + 1], sizeof(msg_t) * (size_t)(NM - s_gen_idx - 1)); NM--;
            }
            s_gen_idx = -1;
            aik_settle_later();
            if (s_vpage) lv_async_call(v_open_pending, NULL);
        }
        render();
        break;
    case KV_EV_LEVEL: s_vlevel = e->level; break;
    case KV_EV_USER_PARTIAL:
        snprintf(s_listen, sizeof s_listen, "%s", e->text ? e->text : "");
        if (s_partial) {
            bool follow = !lv_obj_is_scrolling(s_right) && lv_obj_get_scroll_bottom(s_right)<24;
            kui_label_safe_text(s_partial,s_listen);
            if (follow) { lv_obj_update_layout(s_right); lv_obj_scroll_to_y(s_right,LV_COORD_MAX,LV_ANIM_OFF); }
        } else render();
        break;
    case KV_EV_USER_FINAL:
        if (e->detail && !strcmp(e->detail, "placeholder")) {          /* 实时模式：转录稍后才到，先占位保证顺序 */
            push(false, "…"); s_vuser = NM - 1; v_ai_msg();
        } else if (e->text && *e->text) {
            if (s_vuser >= 0 && s_vuser < NM && !M[s_vuser].ai) { free(M[s_vuser].text); M[s_vuser].text = strdup(e->text); s_vuser = -1; }
            else { cut_gen(); tts_stop_all(); push(false, e->text); v_ai_msg(); }
            log_msg(false, e->text, false); ltm_extract(e->text);
        }
        s_listen[0] = 0;
        render();
        break;
    case KV_EV_EMOTION: aik_emotion(e->text); break;
    case KV_EV_AI_DELTA:
        v_ai_msg();
        free(M[s_gen_idx].text); M[s_gen_idx].text = strdup(e->text ? e->text : ""); M[s_gen_idx].thinking = false;
        live_update();
        break;
    case KV_EV_AI_DONE: {
        if (s_gen_idx < 0 || s_gen_idx >= NM) break;
        msg_t *m = &M[s_gen_idx];
        free(m->text); m->text = strdup(e->text ? e->text : "");
        m->streaming = false; m->thinking = false;
        bool cut = e->detail && !strcmp(e->detail, "cut");
        if (cut || (e->err == KV_E_NET && m->text[0])) { m->cut = true; if (m->text[0]) log_msg(true, m->text, true); }
        else if (!e->err && m->text[0]) { log_msg(true, m->text, false); extern void r43_after_reply(void); r43_after_reply(); }
        if (!m->text[0] && cut) { free(m->text); m->text = strdup("…"); }
        s_gen_idx = -1;
        if (s_flush) { lv_timer_delete(s_flush); s_flush = NULL; }
        if (s_vpage) { kv_stop(); }          /* 有页面要打开：本轮结束就收尾，不再连续聆听 */
        render();
        break;
    }
    case KV_EV_TOOL: break;
    case KV_EV_ERROR:
        if (e->err == KV_E_NOSPEECH) { kui_toast(kv_str(KS_NOSPEECH, g_set.ui_lang)); break; }
        { msg_t *m = push(true, ""); m->verr = e->err; }
        if (aik_active) kobi_emote(KOBI, "aggrieved", 1800);
        render();
        break;
    default: break;
    }
}
static void v_err_now(kv_err_t r)
{
    if (r == KV_OK) return;
    msg_t *m = push(true, ""); m->verr = r == KV_E_SERVER ? KV_E_SERVER : r;   /* 未配置 / 错误 */
    if (aik_active) kobi_emote(KOBI, "aggrieved", 1800);
    render();
}
/* 点屏打断：语音会话进行中点屏幕（左侧 Kobi 区域或右侧文字区）= 打断。
 * AI 页 Kobi 不接受触摸互动（设计总纲 2.2 / 第 12 节）：这里不开始对话，Kobi 也不做触摸反应，只负责打断。 */
static void vtap_cb(lv_event_t *e)
{
    (void)e;
    if (kv_busy()) kv_interrupt();
}
#ifdef KOBI_SIM
/* 模拟器联调用：当前语音状态与对话气泡（只在模拟器编译） */
int ai_voice_debug_state(void) { return (int)s_vst; }
void ai_debug_ask(const char *q) { ask(q, false); }   /* r4.2：与键盘提交同一路径（文字聊天 + 工具循环） */
int ai_voice_debug_dump(char *out, size_t cap)
{
    size_t o = 0; out[0] = 0;
    for (int i = 0; i < NM && o + 8 < cap; i++)
        o += (size_t)snprintf(out + o, cap - o, "%s%s%s|%s\n", M[i].ai ? "AI" : "ME", M[i].cut ? "(cut)" : "", M[i].verr ? "(err)" : "", M[i].text ? M[i].text : "");
    return NM;
}
#endif
/* BOOT 短按：语音会话中 = 打断；否则返回 false（由调用方按原规则熄屏/亮屏） */
bool ai_voice_key(void)
{
    if (kv_busy()) { kv_interrupt(); return true; }
    return false;
}

/* ================= 输入 ================= */
static void kb_done(const char *text, void *ud) { (void)ud; if (text && *text) ask(text, true); }
static void kb_cb(lv_event_t *e) { (void)e; kui_keyboard_open("输入问题", "", false, kb_done, NULL); }
static void play_cb(lv_event_t *e)
{
    (void)e;
    if (s_speaking) { tts_stop_all(); render(); return; }
    for (int i = NM - 1; i >= 0; i--) if (M[i].ai && M[i].text[0] && !M[i].err) {
        read_reply(M[i].text);
        break;
    }
}

/* 按住说话：松开发送，上滑取消；09：启动失败立即结束本次按压，不上传；第 3 节：15 秒上限即结束并提示 */
static void stt_edit_done(const char *t, void *ud) { (void)ud; if (t && *t) ask(t, true); }
static vp_t s_vp;
static uint32_t s_stt_seq;
static void stt_cb(const char *text, const char *err, void *ud)
{
    if ((uint32_t)(uintptr_t)ud != s_stt_seq) return;   /* 旧识别结果：丢弃 */
    s_listen[0] = 0;
    if (err || !text || !*text) {
        ST = S_IDLE;
        kui_toast(err ? err : "没有听清，请再说一次");
        render();
        return;
    }
    if (!g_ai.stt.stream) { ST = S_IDLE; render(); kui_keyboard_open("确认识别结果", text, false, stt_edit_done, NULL); return; }   /* 「自动发送」（识别后自动发送）关闭：先确认再发送 */
    ask(text, true);
}
static void rec_finish(bool cancel)
{
    REC.on = false;
    if (s_vptt) {   /* r4：按住说话松开 = 本句结束；上滑松开 = 取消 */
        s_vptt = false;
        lv_obj_set_style_bg_color(s_mic, T.primary, 0); lv_obj_set_style_radius(s_mic, 19, 0);
        lv_label_set_text(s_mic_l, ""); lv_obj_remove_flag(s_mic_ic, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_wave, LV_OBJ_FLAG_HIDDEN);
        if (cancel) kv_interrupt(); else kv_ptt_release();
        return;
    }
    lv_obj_set_style_bg_color(s_mic, T.primary, 0);
    lv_obj_set_style_radius(s_mic, 19, 0);
    lv_label_set_text(s_mic_l, "");
    lv_obj_remove_flag(s_mic_ic, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_wave, LV_OBJ_FLAG_HIDDEN);
    vp_act_t act = vp_release(&s_vp, cancel, lv_tick_get());
    if (act == VP_ACT_NONE) { ST = s_req >= 0 ? S_REPLY : S_IDLE; render(); return; }
    if (act == VP_ACT_CANCEL) { hal_rec_cancel(); ST = s_req >= 0 ? S_REPLY : S_IDLE; render(); return; }
    hal_rec_stop();
    if (!kobi_settings_ai_ready(&g_set)) { hal_rec_cancel(); ST = S_IDLE; ask("（语音）", true); return; }
    ST = S_THINK;
    snprintf(s_listen, sizeof s_listen, "识别中…");
    render();
    hal_ai_cfg_t cfg;
    if (!voice_cfg(false, &cfg)) { hal_rec_cancel(); s_listen[0] = 0; ST = S_IDLE; kui_toast("STT 未配置：设置 › AI 服务 › 语音服务"); render(); return; }
    hal_stt_async(&cfg, stt_lang_code(g_set.lang), stt_cb, (void *)(uintptr_t)(++s_stt_seq));   /* 识别语言跟随设置 */
}
static void wave_tick(lv_timer_t *t)
{
    (void)t;
    bool handsfree=!REC.on && s_vst==KV_ST_LISTENING;
    if ((!REC.on && !handsfree) || !s_wave) return;
    if (REC.on && !s_vptt && (vp_tick(&s_vp, lv_tick_get()) || hal_rec_limit_hit())) { kui_toast("已到 15 秒上限，已结束录音"); rec_finish(false); return; }
    float lv = (handsfree || s_vptt) ? s_vlevel : hal_rec_level();
    uint32_t now = lv_tick_get();
    for (int i = 0; i < 14; i++) {
        float h = 5 + fabsf(sinf(now / 160.f + i * .8f)) * 16 * (.35f + .65f * lv) * kui_rnd(.6f, 1);
        lv_obj_set_height(s_bars[i], (int32_t)h);
    }
    lv_obj_set_style_opa(s_wave, REC.on && REC.cancel ? 0 : 255, 0);
}
/* r4.3.2：「未配置」与「麦克风硬件不可用」分开提示（以前统一成「麦克风不可用」） */
extern const char *kvui_missing(void);
static const char *mic_fail_text(void)
{
    switch (hal_mic_state()) {
    case HAL_MIC_BUSY: return "麦克风正被占用（语音对话 / 播放中），稍后再试";
    case HAL_MIC_CODEC: return "麦克风不可用：音频芯片初始化失败，请回传串口日志";
    case HAL_MIC_NOMEM: return "麦克风不可用：内存不足，请回传串口日志";
    default: return "麦克风不可用，请回传串口日志";
    }
}
static void voice_nocfg_toast(void)
{
    static char t[128];
    if (!kvui_available()) { kui_toast("语音模块没有启动（内存不足），请回传串口日志"); return; }
    const char *m = kvui_missing();
    snprintf(t, sizeof t, "语音未配置：缺%s · 在手机 App 或 设置 › AI 服务 › 语音服务 填写", m ? kp_voice_missing_text(m) : "语音服务");
    kui_toast(t);
}
void ai_voice_err_text(int err, char *out, size_t cap)
{
    int l = g_set.ui_lang;
    if (err == KV_E_NOCFG) { const char *m = kvui_missing(); snprintf(out, cap, "%s · 缺%s", kv_str(KS_NOCFG, l), m ? kp_voice_missing_text(m) : "语音服务"); }
    else if (err == KV_E_AUDIO) snprintf(out, cap, "%s · %s", kv_str(KS_ERROR, l), mic_fail_text());
    else snprintf(out, cap, "%s · %s", kv_str(KS_ERROR, l), kv_err_reason((kv_err_t)err));
}
void ai_start_wake_capture(void)
{
    if (!s_visible || REC.on || kv_busy()) return;
    if (!kvui_ready()) { v_err_now(KV_E_NOCFG); return; }
    cut_gen();
    s_vptt=false; s_vlevel=0;
    kv_err_t err=kvui_start(false);
    if (err) v_err_now(err);
}
static void mic_ev(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
    if (c == LV_EVENT_PRESSED && kvui_available() && kvui_ready()) {   /* r4：语音已配置 → 流式识别的按住说话 */
        if (kv_busy()) { kv_interrupt(); return; }
        cut_gen(); tts_stop_all();
        kv_err_t r = kvui_start(true);
        if (r) { v_err_now(r); return; }
        s_vptt = true; REC.on = true; REC.cancel = false; REC.t0 = lv_tick_get(); REC.start = p;
        lv_obj_set_style_radius(s_mic, 12, 0);
        lv_obj_add_flag(s_mic_ic, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_wave, LV_OBJ_FLAG_HIDDEN);
        render();
        return;
    }
    if (c == LV_EVENT_PRESSED) {
        /* 旧的「整段录音 → STT」路径只在旧 STT 已配置时使用；都没配 → 明确说缺什么，不去开麦克风 */
        hal_ai_cfg_t lc;
        if (!voice_cfg(false, &lc)) { memset(&lc, 0, sizeof lc); REC.on = false; voice_nocfg_toast(); return; }
        memset(&lc, 0, sizeof lc);
        tts_stop_all();
        bool ok = hal_rec_start();
        vp_press(&s_vp, ok, lv_tick_get());
        if (!ok) { kui_toast(mic_fail_text()); REC.on = false; return; }   /* 启动失败：本次按压直接结束 */
        REC.on = true; REC.cancel = false; REC.t0 = lv_tick_get(); REC.start = p;
        ST = S_LISTEN; s_listen[0] = 0;
        lv_obj_set_style_radius(s_mic, 12, 0);
        lv_obj_add_flag(s_mic_ic, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_wave, LV_OBJ_FLAG_HIDDEN);
        render();
    } else if (c == LV_EVENT_PRESSING && REC.on) {
        bool cc = (p.y - REC.start.y) < -46;
        if (cc != REC.cancel) {
            REC.cancel = cc;
            lv_obj_set_style_bg_color(s_mic, cc ? T.error : T.primary, 0);
            lv_label_set_text(s_mic_l, cc ? "松开取消" : "");
        }
    } else if ((c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) && REC.on) {
        rec_finish(REC.cancel);
    }
}
/* 第 4 节：页面不可见或熄屏时暂停动画与波形定时器 */
void kui_anim_visibility(bool on)
{
    bool run = on && s_visible;
    if (s_aik_timer) { if (run) lv_timer_resume(s_aik_timer); else lv_timer_pause(s_aik_timer); }
    if (s_wave_timer) { if (run) lv_timer_resume(s_wave_timer); else lv_timer_pause(s_wave_timer); }
}

/* 桌面 → AI 跟手进度 */
void ai_apply_progress(float p)
{
    if (!s_root) return;
    /* 原型整页 opacity → 固件只给三块内容各自设 opa（LVGL 9 的 opa 不生成离屏图层），背景透明处不参与混合 */
    lv_opa_t o = (lv_opa_t)(LV_CLAMP(0.f, p * 1.3f, 1.f) * 255);
    for (uint32_t i = 0; i < lv_obj_get_child_count(s_root); i++) {
        lv_obj_t *obj = lv_obj_get_child(s_root,(int32_t)i);
        if (obj==s_interrupt || (obj==s_right && !lv_obj_get_child_count(obj))) continue;
        if (lv_obj_get_style_opa(obj,0)!=o) lv_obj_set_style_opa(obj,o,0);
    }
    if (s_right && lv_obj_get_child_count(s_right)) lv_obj_set_style_translate_x(s_right, (int32_t)((1 - p) * 48), 0);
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
    /* r4：点屏打断区（只在语音会话进行中起作用；不开始对话，Kobi 不响应触摸） */
    lv_obj_t *kt = s_interrupt = kui_obj(root);
    lv_obj_set_pos(kt, 0, 40); lv_obj_set_size(kt, 112, 136);
    lv_obj_add_flag(kt, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(kt, vtap_cb, LV_EVENT_CLICKED, NULL);
    s_right = lv_obj_create(root);
    lv_obj_remove_style_all(s_right);
    lv_obj_set_pos(s_right, 116, 0);
    lv_obj_set_size(s_right, 320 - 116, 240 - 48);
    lv_obj_set_style_pad_top(s_right, 10, 0); lv_obj_set_style_pad_bottom(s_right, 10, 0);
    lv_obj_set_style_pad_left(s_right, 4, 0); lv_obj_set_style_pad_right(s_right, 12, 0);
    lv_obj_set_flex_flow(s_right, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_right, LV_DIR_VER);
    lv_obj_add_flag(s_right, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_right, vtap_cb, LV_EVENT_CLICKED, NULL);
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
    kui_anim_visibility(true);
    restore_session();
    render();
}
/* r4.0：字号设置改了，对话原地重排（不打断生成与语音） */
void ai_font_changed(void) { if (s_visible) render(); }
static void destroy(void)
{
    s_visible = false;
    if (!s_vrebuild && kv_busy()) { if (s_vptt) { s_vptt = false; REC.on = false; } kv_stop(); }   /* 离开 AI 页结束语音会话；工具切换主题的重建除外 */
    if (REC.on) { hal_rec_cancel(); REC.on = false; vp_release(&s_vp, true, lv_tick_get()); }
    if (s_flush) { lv_timer_delete(s_flush); s_flush = NULL; }
    s_partial = s_live = NULL;
    kui_anim_visibility(false);
    if (ST == S_LISTEN) ST = S_IDLE;
    tts_stop_all();
    s_interrupt = s_root = s_right = s_bot = s_tag = s_mic = s_mic_l = s_mic_ic = s_play_ic = s_wave = NULL;
}
const kui_page_def_t PAGE_AI = {"ai", create, destroy, true};
