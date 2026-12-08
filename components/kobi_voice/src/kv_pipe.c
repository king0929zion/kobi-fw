/* kobi_voice 对话运行时：会话线程 + 合成线程 + 播放线程。
 *   三段式：Paraformer（WS）→ chat/completions（SSE，tools）→ CosyVoice（WS，按句流式）→ 环形缓冲 → 扬声器
 *   实时：Qwen-Omni-Realtime（WS，Manual 轮次）→ response.audio.delta → 环形缓冲 → 扬声器
 * 半双工：说话时不读麦克风（ESP32-C5 无 AEC），打断只能点屏/按键（kv_interrupt）。
 * 状态机思路（idle → listening → thinking → speaking → idle/再听）参考小智 AI（MIT），C 重新实现。 */
#include "kv_core.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define OS kv_os()
#define RATE 24000
#define MIC_CHUNK 2400             /* 100 ms */
#define RING_SAMPLES (RATE * 12)   /* 12 s 播放缓冲（PSRAM） */
#define PREBUF (RATE / 4)          /* 250 ms 预缓冲 */

typedef struct {
    kv_host_t host;
    void *mx;
    volatile bool running, cancel, ptt_end, stopping;
    volatile kv_state_t state;
    uint32_t turn;
    kv_config_t cfg;
    bool ptt;
    bool test_only;
    /* 播放 */
    kv_ring_t ring; int16_t *ring_mem;
    volatile bool player_on, first_audio;
    /* 唤醒 */
    volatile bool wake_on, wake_thread;
} kv_ctx_t;
static kv_ctx_t K;

/* ---------------- 事件 ---------------- */
static void emit(kv_ev_type_t t, kv_err_t err, const char *text, const char *detail, float level)
{
    if (!K.host.on_event) return;
    kv_event_t e = {.type = t, .state = K.state, .err = err, .text = text, .detail = detail, .level = level, .turn = K.turn};
    K.host.on_event(&e, K.host.ud);
}
static void set_state(kv_state_t s)
{
    if (K.state == s) return;
    K.state = s;
    emit(KV_EV_STATE, KV_OK, NULL, NULL, 0);
}
static void logm(const char *m) { if (OS && OS->log) OS->log(m); }

kv_state_t kv_state(void) { return K.state; }
bool kv_busy(void) { return K.running; }

bool kv_init(const kv_host_t *host)
{
    if (!OS) return false;
    if (host) K.host = *host;
    if (!K.mx) K.mx = OS->mutex_new();
    if (!K.ring_mem) K.ring_mem = (int16_t *)OS->big_alloc(RING_SAMPLES * sizeof(int16_t));
    return K.mx && K.ring_mem;
}

/* ---------------- 播放线程 ---------------- */
static void player_task(void *arg)
{
    (void)arg;
    int16_t buf[480];
    bool powered = false;
    while (1) {
        if (K.cancel) break;
        OS->lock(K.mx);
        int n = kv_ring_read(&K.ring, buf, 480);
        bool drained = kv_ring_drained(&K.ring);
        OS->unlock(K.mx);
        if (n > 0) {
            if (!powered) { OS->spk_power(true); powered = true; }
            if (!K.first_audio) { K.first_audio = true; set_state(KV_ST_SPEAKING); }
            OS->spk_write(buf, n);
        } else if (drained) break;
        else OS->sleep_ms(10);
    }
    if (powered) { OS->sleep_ms(60); OS->spk_power(false); }
    K.player_on = false;
}
static void player_begin(void)
{
    OS->lock(K.mx);
    kv_ring_init(&K.ring, K.ring_mem, RING_SAMPLES, PREBUF);
    OS->unlock(K.mx);
    K.first_audio = false;
    K.player_on = true;
    if (!OS->thread(player_task, NULL, 4096, 6, "kv_play")) K.player_on = false;
}
/* 写入环形缓冲；满了等待（TCP 背压），取消时放弃 */
static void ring_push(const int16_t *pcm, int n)
{
    while (n > 0 && !K.cancel) {
        OS->lock(K.mx); int k = kv_ring_write(&K.ring, pcm, n); OS->unlock(K.mx);
        pcm += k; n -= k;
        if (n > 0) OS->sleep_ms(20);
    }
}
static void ring_end(void) { OS->lock(K.mx); kv_ring_eos(&K.ring); OS->unlock(K.mx); }
static void ring_flush(void) { OS->lock(K.mx); kv_ring_flush(&K.ring); OS->unlock(K.mx); }
static void player_wait(int max_ms)
{
    uint32_t t0 = OS->now_ms();
    while (K.player_on && (int)(OS->now_ms() - t0) < max_ms) OS->sleep_ms(20);
}

/* ---------------- 公共 ---------------- */
static void auth_hdr(char *out, size_t cap, const char *key) { snprintf(out, cap, "Authorization: Bearer %s\r\n", key); }
static kv_err_t ws_err(const kv_ws_t *ws, int rc) { (void)ws; return rc == -401 ? KV_E_AUTH : rc == -2 ? KV_E_TIMEOUT : KV_E_NET; }
static void wipe(char *s, size_t n) { volatile char *p = s; while (n--) *p++ = 0; }
static bool is_ws_url(const char *h) { return !strncmp(h, "ws://", 5) || !strncmp(h, "wss://", 6); }
/* ds_host 可写成完整 ws:// 前缀（本地 mock 测试用）；否则按 wss://host 拼 */
static void ds_url(char *out, size_t cap, const char *path)
{
    const char *h = K.cfg.set.ds_host;
    if (is_ws_url(h)) snprintf(out, cap, "%s%s", h, path);
    else snprintf(out, cap, "wss://%s%s", h, path);
}

/* 等某个 DashScope 事件：返回 KD_* 或 -1 断开 / 0 超时 */
static int dash_wait(kv_ws_t *ws, kd_ev_t want, int timeout_ms, kd_event_t *ev)
{
    uint32_t t0 = OS->now_ms();
    while (!K.cancel) {
        int left = timeout_ms - (int)(OS->now_ms() - t0); if (left <= 0) return 0;
        int op = kv_ws_recv(ws, left > 100 ? 100 : left);
        if (op < 0 || op == KV_WS_CLOSE) return -1;
        if (op == KV_WS_TEXT && kv_dash_parse((const char *)ws->msg, ev)) {
            if (ev->ev == want || ev->ev == KD_FAILED) return ev->ev;
        }
    }
    return -2;
}

/* ================= 三段式：识别 ================= */
static kv_err_t listen_stt(bool ptt, char *out, size_t cap, bool *spoke)
{
    out[0] = 0; *spoke = false;
    char url[200], hdr[256], tid[37];
    ds_url(url, sizeof url, "/api-ws/v1/inference");
    auth_hdr(hdr, sizeof hdr, K.cfg.ds_key);
    kv_ws_t ws;
    int rc = kv_ws_connect(&ws, url, hdr, 8000);
    wipe(hdr, sizeof hdr);
    if (rc) { logm("stt: connect failed"); return ws_err(&ws, rc); }
    kv_uuid(tid, OS->rand32);
    char *rt = kv_asr_run_task(tid, K.cfg.set.stt_model, RATE, K.cfg.lang_hint);
    kv_ws_send_text(&ws, rt); free(rt);
    kd_event_t ev;
    int w = dash_wait(&ws, KD_STARTED, 6000, &ev);
    if (w != KD_STARTED) { kv_ws_close(&ws); return w == KD_FAILED ? KV_E_SERVER : w == 0 ? KV_E_TIMEOUT : K.cancel ? KV_OK : KV_E_NET; }
    set_state(KV_ST_LISTENING);
    kv_vad_t vad; kv_vad_init(&vad, 800, ptt ? 15000 : 6000, 15000);
    int16_t *pcm = (int16_t *)malloc(MIC_CHUNK * 2);
    char partial[512] = "";
    kv_err_t err = KV_OK;
    uint32_t lv_t = 0;
    while (!K.cancel && pcm) {
        int n = OS->mic_read(pcm, MIC_CHUNK, 300);
        if (n <= 0) { err = KV_E_AUDIO; break; }
        if (kv_ws_send(&ws, KV_WS_BIN, pcm, (size_t)n * 2) < 0) { err = KV_E_NET; break; }
        bool end = kv_vad_feed(&vad, pcm, n, RATE);
        if (OS->now_ms() - lv_t > 90) { lv_t = OS->now_ms(); emit(KV_EV_LEVEL, KV_OK, NULL, NULL, kv_rms(pcm, n) / 6000.f > 1 ? 1 : kv_rms(pcm, n) / 6000.f); }
        /* 非阻塞收识别结果 */
        int op;
        while ((op = kv_ws_recv(&ws, 0)) == KV_WS_TEXT) {
            if (!kv_dash_parse((const char *)ws.msg, &ev)) continue;
            if (ev.ev == KD_FAILED) { err = KV_E_SERVER; break; }
            if (ev.ev == KD_RESULT && !ev.heartbeat && ev.text[0]) {
                if (ev.sentence_end) { strncat(out, ev.text, cap - strlen(out) - 1); partial[0] = 0; }
                else snprintf(partial, sizeof partial, "%s", ev.text);
                char show[1024]; snprintf(show, sizeof show, "%s%s", out, partial);
                emit(KV_EV_USER_PARTIAL, KV_OK, show, NULL, 0);
            }
        }
        if (op < 0 || err) { if (!err) err = KV_E_NET; break; }
        if (ptt) { if (K.ptt_end || vad.timeout) break; }
        else if (end) break;
    }
    free(pcm);
    *spoke = vad.speaking || out[0] || partial[0];
    if (!err && !K.cancel && !ptt && !*spoke) err = KV_E_NOSPEECH;    /* 一直没说话：不等识别结果 */
    if (!err && !K.cancel) {
        set_state(KV_ST_THINKING);
        char *fin = kv_dash_finish_task(tid, false);
        kv_ws_send_text(&ws, fin); free(fin);
        uint32_t t0 = OS->now_ms();
        while ((int)(OS->now_ms() - t0) < 6000 && !K.cancel) {
            int op = kv_ws_recv(&ws, 100);
            if (op < 0 || op == KV_WS_CLOSE) break;
            if (op != KV_WS_TEXT || !kv_dash_parse((const char *)ws.msg, &ev)) continue;
            if (ev.ev == KD_RESULT && ev.sentence_end && !ev.heartbeat) { strncat(out, ev.text, cap - strlen(out) - 1); partial[0] = 0; }
            else if (ev.ev == KD_RESULT && !ev.heartbeat) snprintf(partial, sizeof partial, "%s", ev.text);
            else if (ev.ev == KD_FINISHED) break;
            else if (ev.ev == KD_FAILED) { err = KV_E_SERVER; break; }
        }
        if (!out[0] && partial[0]) snprintf(out, cap, "%s", partial);
    }
    kv_ws_close(&ws);
    if (!err && !K.cancel && !out[0]) err = KV_E_NOSPEECH;
    return err;
}

/* ================= 三段式：合成线程 ================= */
#define TQ_MAX 16
typedef struct {
    char *q[TQ_MAX]; int head, n;
    volatile bool input_done, done, started;
    volatile kv_err_t err;
    const char *fixed_text;      /* 测试按钮：固定一句 */
} tts_ctx_t;
static tts_ctx_t T;
static void tq_push(const char *s, int len)
{
    while (len > 0 && (s[0] == ' ' || s[0] == '\n')) { s++; len--; }
    if (len <= 0) return;
    char *x = (char *)malloc((size_t)len + 1); if (!x) return;
    memcpy(x, s, (size_t)len); x[len] = 0;
    OS->lock(K.mx);
    if (T.n < TQ_MAX) { T.q[(T.head + T.n) % TQ_MAX] = x; T.n++; x = NULL; }
    OS->unlock(K.mx);
    if (x) {   /* 队列满：等合成线程取走（文本比音频快，正常不会满） */
        while (!K.cancel && !T.done) { OS->sleep_ms(30); OS->lock(K.mx); if (T.n < TQ_MAX) { T.q[(T.head + T.n) % TQ_MAX] = x; T.n++; x = NULL; } OS->unlock(K.mx); if (!x) break; }
        free(x);
    }
}
static char *tq_pop(void)
{
    char *x = NULL;
    OS->lock(K.mx);
    if (T.n) { x = T.q[T.head]; T.head = (T.head + 1) % TQ_MAX; T.n--; }
    OS->unlock(K.mx);
    return x;
}
static void tq_clear(void) { char *x; while ((x = tq_pop())) free(x); }
static void tts_task(void *arg)
{
    (void)arg;
    char url[200], hdr[256], tid[37];
    ds_url(url, sizeof url, "/api-ws/v1/inference");
    auth_hdr(hdr, sizeof hdr, K.cfg.ds_key);
    kv_ws_t ws;
    int rc = kv_ws_connect(&ws, url, hdr, 8000);
    wipe(hdr, sizeof hdr);
    if (rc) { T.err = ws_err(&ws, rc); goto out; }
    kv_uuid(tid, OS->rand32);
    char *rt = kv_tts_run_task(tid, K.cfg.set.tts_model, K.cfg.set.tts_voice, RATE, 50, kv_tts_rate(K.cfg.set.tts_speed));
    kv_ws_send_text(&ws, rt); free(rt);
    kd_event_t ev;
    int w = dash_wait(&ws, KD_STARTED, 6000, &ev);
    if (w != KD_STARTED) { T.err = w == KD_FAILED ? KV_E_SERVER : w == 0 ? KV_E_TIMEOUT : K.cancel ? KV_OK : KV_E_NET; goto close; }
    T.started = true;
    bool fin_sent = false;
    uint32_t last_rx = OS->now_ms(), last_tx = OS->now_ms();
    while (1) {
        if (K.cancel) {   /* 打断：finish-task + directive=cancel，服务端立刻 task-finished、不再出音频 */
            char *f = kv_dash_finish_task(tid, true); kv_ws_send_text(&ws, f); free(f);
            uint32_t t0 = OS->now_ms();
            while ((int)(OS->now_ms() - t0) < 600) { int op = kv_ws_recv(&ws, 100); if (op < 0) break; if (op == KV_WS_TEXT && kv_dash_parse((const char *)ws.msg, &ev) && ev.ev == KD_FINISHED) break; }
            break;
        }
        char *s = fin_sent ? NULL : tq_pop();
        if (s) {
            char *c = kv_tts_continue(tid, s); kv_ws_send_text(&ws, c); free(c); free(s);
            last_tx = OS->now_ms();
        } else if (!fin_sent && T.input_done) {
            char *f = kv_dash_finish_task(tid, false); kv_ws_send_text(&ws, f); free(f); fin_sent = true; last_rx = OS->now_ms();
        } else if (!fin_sent && (int)(OS->now_ms() - last_tx) > 20000) {
            /* 文档：continue-task 间隔不得超过 23 秒；对话卡住时主动结束 */
            char *f = kv_dash_finish_task(tid, false); kv_ws_send_text(&ws, f); free(f); fin_sent = true; last_rx = OS->now_ms();
        }
        int op = kv_ws_recv(&ws, 20);
        if (op < 0 || op == KV_WS_CLOSE) { if (!fin_sent || !T.done) T.err = KV_E_NET; break; }
        if (op == KV_WS_BIN) { ring_push((const int16_t *)ws.msg, (int)(ws.msg_len / 2)); last_rx = OS->now_ms(); }
        else if (op == KV_WS_TEXT && kv_dash_parse((const char *)ws.msg, &ev)) {
            last_rx = OS->now_ms();
            if (ev.ev == KD_FINISHED) break;
            if (ev.ev == KD_FAILED) { T.err = KV_E_SERVER; logm("tts: task-failed"); break; }
        }
        if (fin_sent && (int)(OS->now_ms() - last_rx) > 15000) { T.err = KV_E_TIMEOUT; break; }
    }
close:
    kv_ws_close(&ws);
out:
    ring_end();
    T.done = true;
}
static bool tts_begin(void)
{
    tq_clear();
    T.head = T.n = 0; T.input_done = T.done = T.started = false; T.err = KV_OK;
    player_begin();
    if (!OS->thread(tts_task, NULL, 8192, 5, "kv_tts")) { T.done = true; T.err = KV_E_MEM; ring_end(); return false; }
    return true;
}
static void tts_wait(void)
{
    while (!T.done) OS->sleep_ms(20);
    player_wait(K.cancel ? 1000 : 120000);
    tq_clear();
}

/* ================= 三段式：对话（SSE + tools） ================= */
typedef struct {
    char *raw; size_t raw_len;
    char emo[24]; bool emo_sent;
    int vis_said;              /* 可见文字中已送去合成的位置 */
    char *visible;             /* 当前完整可见文字 */
} gen_t;
static gen_t G;
static void gen_reset(void) { free(G.raw); free(G.visible); memset(&G, 0, sizeof G); }
static void on_content(const char *d, void *ud)
{
    (void)ud;
    size_t dl = strlen(d);
    char *x = (char *)realloc(G.raw, G.raw_len + dl + 1); if (!x) return;
    G.raw = x; memcpy(G.raw + G.raw_len, d, dl + 1); G.raw_len += dl;
    const char *vis; bool pend; char emo[24];
    bool has = kv_strip_emo(G.raw, emo, sizeof emo, &vis, &pend);
    if (has && !G.emo_sent) { G.emo_sent = true; snprintf(G.emo, sizeof G.emo, "%s", emo); emit(KV_EV_EMOTION, KV_OK, G.emo, NULL, 0); }
    if (pend) return;
    free(G.visible); G.visible = strdup(vis);
    if (!G.visible) return;
    emit(KV_EV_AI_DELTA, KV_OK, G.visible, NULL, 0);
    int e;
    while ((e = kv_sentence_cut(G.visible, G.vis_said, false)) > 0) { tq_push(G.visible + G.vis_said, e - G.vis_said); G.vis_said = e; }
}
static void sse_data(const char *d, size_t n, void *ud) { kv_sse_feed((kv_sse_t *)ud, d, n, on_content, NULL); }
static void join_url(char *out, size_t cap, const char *base, const char *path)
{
    snprintf(out, cap, "%s", base); size_t n = strlen(out); while (n && out[n - 1] == '/') out[--n] = 0;
    strncat(out, path, cap - strlen(out) - 1);
}
static kv_err_t think_and_speak(const char *user_text)
{
    char *msgs = K.host.build_msgs ? K.host.build_msgs(user_text, K.host.ud) : NULL;
    if (!msgs) return KV_E_MEM;
    gen_reset();
    tts_begin();
    kv_err_t err = KV_OK;
    char url[220], hdr[256];
    join_url(url, sizeof url, K.cfg.chat_base, "/chat/completions");
    for (int round = 0; round < 3 && !K.cancel; round++) {
        char *body = kv_chat_body(K.cfg.chat_model, msgs, kv_tools_openai(), K.cfg.max_tokens, K.cfg.chat_base);
        kv_sse_t sse; kv_sse_init(&sse);
        auth_hdr(hdr, sizeof hdr, K.cfg.chat_key);
        int st = kv_http_post_stream(url, hdr, body, 30000, sse_data, &sse, &K.cancel);
        wipe(hdr, sizeof hdr);
        free(body);
        if (K.cancel) { kv_sse_free(&sse); break; }
        if (st == 401 || st == 403) err = KV_E_AUTH;
        else if (st >= 400) err = KV_E_SERVER;
        else if (st == -2) err = KV_E_TIMEOUT;
        else if (st < 0) err = KV_E_NET;
        else if (sse.api_error) err = KV_E_SERVER;
        else if (!sse.done && !sse.finish[0]) err = KV_E_NET;    /* 流被截断 */
        if (err) { kv_sse_free(&sse); break; }
        if (sse.n_tc > 0 && (!strcmp(sse.finish, "tool_calls") || !G.raw_len)) {
            const char *res[KV_TC_MAX] = {0}; char *buf[KV_TC_MAX] = {0};
            for (int i = 0; i < sse.n_tc; i++) {
                buf[i] = (char *)calloc(1, 512);
                if (!buf[i]) continue;
                bool ok = kv_tool_known(sse.tc[i].name) && K.host.tool_exec &&
                          K.host.tool_exec(sse.tc[i].name, sse.tc[i].args ? sse.tc[i].args : "{}", buf[i], 512, K.host.ud);
                if (!ok && !buf[i][0]) snprintf(buf[i], 512, "{\"ok\":false,\"error\":\"unsupported\"}");
                res[i] = buf[i];
                emit(KV_EV_TOOL, KV_OK, sse.tc[i].name, buf[i], 0);
            }
            char *m2 = kv_msgs_append_tools(msgs, &sse, res);
            for (int i = 0; i < sse.n_tc; i++) free(buf[i]);
            kv_sse_free(&sse);
            if (!m2) { err = KV_E_MEM; break; }
            free(msgs); msgs = m2;
            continue;
        }
        kv_sse_free(&sse);
        break;
    }
    free(msgs);
    /* 剩余文字送合成 */
    if (!K.cancel && G.visible) {
        int n = (int)strlen(G.visible);
        if (G.vis_said < n) tq_push(G.visible + G.vis_said, n - G.vis_said);
    }
    T.input_done = true;
    tts_wait();
    if (!err && !K.cancel && T.err) err = T.err;
    emit(KV_EV_AI_DONE, K.cancel ? KV_E_NET : err, G.visible ? G.visible : "", K.cancel ? "cut" : NULL, 0);
    gen_reset();
    return err;
}

static void session_pipe(void)
{
    bool first = true;
    while (!K.cancel) {
        char text[1024]; bool spoke = false;
        K.ptt_end = false;
        kv_err_t e = listen_stt(K.ptt && first, text, sizeof text, &spoke);
        if (K.cancel) break;
        if (e == KV_E_NOSPEECH) { if (first) emit(KV_EV_ERROR, e, kv_err_reason(e), NULL, 0); break; }
        if (e) { set_state(KV_ST_ERROR); emit(KV_EV_ERROR, e, kv_err_reason(e), NULL, 0); return; }
        emit(KV_EV_USER_FINAL, KV_OK, text, NULL, 0);
        e = think_and_speak(text);
        if (K.cancel) break;
        if (e) { set_state(KV_ST_ERROR); emit(KV_EV_ERROR, e, kv_err_reason(e), NULL, 0); return; }
        if (!K.cfg.set.continuous || K.ptt) break;
        first = false;
        OS->sleep_ms(300);    /* 扬声器余音散掉再开麦（无 AEC） */
    }
}

/* ================= 实时模式 ================= */
static kv_err_t rt_wait(kv_ws_t *ws, kr_ev_t want, int timeout_ms)
{
    uint32_t t0 = OS->now_ms();
    while (!K.cancel) {
        int left = timeout_ms - (int)(OS->now_ms() - t0); if (left <= 0) return KV_E_TIMEOUT;
        int op = kv_ws_recv(ws, left > 100 ? 100 : left);
        if (op < 0 || op == KV_WS_CLOSE) return KV_E_NET;
        if (op != KV_WS_TEXT) continue;
        kr_event_t e; if (!kv_rt_parse((const char *)ws->msg, &e)) continue;
        kr_ev_t got = e.ev; kv_rt_event_free(&e);
        if (got == KR_ERROR) return KV_E_SERVER;
        if (got == want) return KV_OK;
    }
    return KV_OK;
}
static kv_err_t rt_connect(kv_ws_t *ws)
{
    char url[260], hdr[256], path[120];
    snprintf(path, sizeof path, "/api-ws/v1/realtime?model=%s", K.cfg.set.rt_model);
    ds_url(url, sizeof url, path);
    auth_hdr(hdr, sizeof hdr, K.cfg.ds_key);
    int rc = kv_ws_connect(ws, url, hdr, 8000);
    wipe(hdr, sizeof hdr);
    if (rc) return ws_err(ws, rc);
    kv_err_t e = rt_wait(ws, KR_SESSION_CREATED, 8000);
    if (e) return e;
    char *su = kv_rt_session_update(&K.cfg, kv_tools_realtime());
    if (!su) return KV_E_MEM;
    kv_ws_send_text(ws, su); free(su);
    return rt_wait(ws, KR_SESSION_UPDATED, 8000);
}
static kv_err_t rt_listen(kv_ws_t *ws, bool ptt, bool *spoke)
{
    set_state(KV_ST_LISTENING);
    kv_vad_t vad; kv_vad_init(&vad, 800, ptt ? 15000 : 6000, 15000);
    kv_rs_t rs = {0};
    int16_t *pcm = (int16_t *)malloc(MIC_CHUNK * 2), *p16 = (int16_t *)malloc(MIC_CHUNK * 2);
    kv_err_t err = KV_OK; uint32_t lv_t = 0;
    while (!K.cancel && pcm && p16) {
        int n = OS->mic_read(pcm, MIC_CHUNK, 300);
        if (n <= 0) { err = KV_E_AUDIO; break; }
        int m = kv_resample_24_16(&rs, pcm, n, p16);
        char *ap = kv_rt_append(p16, m);
        if (!ap || kv_ws_send_text(ws, ap) < 0) { free(ap); err = KV_E_NET; break; }
        free(ap);
        bool end = kv_vad_feed(&vad, pcm, n, RATE);
        if (OS->now_ms() - lv_t > 90) { lv_t = OS->now_ms(); float l = kv_rms(pcm, n) / 6000.f; emit(KV_EV_LEVEL, KV_OK, NULL, NULL, l > 1 ? 1 : l); }
        int op;
        while ((op = kv_ws_recv(ws, 0)) == KV_WS_TEXT) {
            kr_event_t e; if (!kv_rt_parse((const char *)ws->msg, &e)) continue;
            bool bad = e.ev == KR_ERROR; kv_rt_event_free(&e);
            if (bad) { err = KV_E_SERVER; break; }
        }
        if (op < 0 || err) { if (!err) err = KV_E_NET; break; }
        if (ptt) { if (K.ptt_end || vad.timeout) break; }
        else if (end) break;
    }
    free(pcm); free(p16);
    *spoke = vad.speaking || (ptt && K.ptt_end && vad.voiced_ms > 0);
    if (!err && !K.cancel && !*spoke && !ptt) err = KV_E_NOSPEECH;
    if (!err && !K.cancel && ptt && vad.t_ms < 300) err = KV_E_NOSPEECH;
    if (err == KV_E_NOSPEECH) { char *c = kv_rt_simple("input_audio_buffer.clear"); kv_ws_send_text(ws, c); free(c); }
    return err;
}
static kv_err_t rt_respond(kv_ws_t *ws)
{
    set_state(KV_ST_THINKING);
    emit(KV_EV_USER_FINAL, KV_OK, "", "placeholder", 0);
    char *c = kv_rt_simple("input_audio_buffer.commit"); kv_ws_send_text(ws, c); free(c);
    c = kv_rt_simple("response.create"); kv_ws_send_text(ws, c); free(c);
    gen_reset();
    player_begin();
    kv_err_t err = KV_OK;
    char call_ids[KV_TC_MAX][64]; char *outs[KV_TC_MAX] = {0}; int ntool = 0;
    uint32_t last = OS->now_ms();
    bool cancel_sent = false;
    while (1) {
        if (K.cancel) {
            if (!cancel_sent) { c = kv_rt_simple("response.cancel"); kv_ws_send_text(ws, c); free(c); cancel_sent = true; }
            ring_flush();
            break;
        }
        int op = kv_ws_recv(ws, 50);
        if (op < 0 || op == KV_WS_CLOSE) { err = KV_E_NET; break; }
        if (op != KV_WS_TEXT) { if ((int)(OS->now_ms() - last) > 20000) { err = KV_E_TIMEOUT; break; } continue; }
        last = OS->now_ms();
        kr_event_t e; if (!kv_rt_parse((const char *)ws->msg, &e)) continue;
        switch (e.ev) {
        case KR_ERROR: err = KV_E_SERVER; break;
        case KR_USER_TRANSCRIPT: if (e.text) emit(KV_EV_USER_FINAL, KV_OK, e.text, NULL, 0); break;
        case KR_AUDIO_DELTA: if (e.audio_len >= 2) ring_push((const int16_t *)e.audio, (int)(e.audio_len / 2)); break;
        case KR_TRANSCRIPT_DELTA: case KR_TEXT_DELTA: if (e.text) { size_t dl = strlen(e.text);
                char *x = (char *)realloc(G.raw, G.raw_len + dl + 1);
                if (x) { G.raw = x; memcpy(G.raw + G.raw_len, e.text, dl + 1); G.raw_len += dl;
                    const char *vis; bool pend; char emo[24];
                    if (kv_strip_emo(G.raw, emo, sizeof emo, &vis, &pend) && !G.emo_sent) { G.emo_sent = true; emit(KV_EV_EMOTION, KV_OK, emo, NULL, 0); }
                    if (!pend) { free(G.visible); G.visible = strdup(vis); if (G.visible) emit(KV_EV_AI_DELTA, KV_OK, G.visible, NULL, 0); } } }
            break;
        case KR_FUNC_DONE:
            if (ntool < KV_TC_MAX) {
                snprintf(call_ids[ntool], 64, "%s", e.call_id);
                outs[ntool] = (char *)calloc(1, 512);
                if (outs[ntool]) {
                    bool ok = kv_tool_known(e.name) && K.host.tool_exec && K.host.tool_exec(e.name, e.args ? e.args : "{}", outs[ntool], 512, K.host.ud);
                    if (!ok && !outs[ntool][0]) snprintf(outs[ntool], 512, "{\"ok\":false,\"error\":\"unsupported\"}");
                    emit(KV_EV_TOOL, KV_OK, e.name, outs[ntool], 0);
                }
                ntool++;
            }
            break;
        case KR_RESP_DONE:
            if (ntool) {   /* 工具结果回传后再 response.create，模型基于结果续答 */
                for (int i = 0; i < ntool; i++) { char *o = kv_rt_tool_output(call_ids[i], outs[i] ? outs[i] : "{}"); kv_ws_send_text(ws, o); free(o); free(outs[i]); outs[i] = NULL; }
                ntool = 0;
                c = kv_rt_simple("response.create"); kv_ws_send_text(ws, c); free(c);
            } else { kv_rt_event_free(&e); goto done; }
            break;
        default: break;
        }
        kv_rt_event_free(&e);
        if (err) break;
    }
done:
    for (int i = 0; i < ntool; i++) free(outs[i]);
    ring_end();
    player_wait(K.cancel ? 1000 : 120000);
    emit(KV_EV_AI_DONE, K.cancel ? KV_E_NET : err, G.visible ? G.visible : "", K.cancel ? "cut" : NULL, 0);
    gen_reset();
    return err;
}
static void session_rt(void)
{
    kv_ws_t ws;
    kv_err_t e = rt_connect(&ws);
    if (e || K.cancel) { kv_ws_close(&ws); if (!K.cancel) { set_state(KV_ST_ERROR); emit(KV_EV_ERROR, e, kv_err_reason(e), NULL, 0); } return; }
    bool first = true;
    while (!K.cancel) {
        bool spoke = false; K.ptt_end = false;
        e = rt_listen(&ws, K.ptt && first, &spoke);
        if (K.cancel) break;
        if (e == KV_E_NOSPEECH) { if (first) emit(KV_EV_ERROR, e, kv_err_reason(e), NULL, 0); break; }
        if (e) break;
        e = rt_respond(&ws);
        if (e || K.cancel) break;
        if (!K.cfg.set.continuous || K.ptt) break;
        first = false;
        OS->sleep_ms(300);
    }
    kv_ws_close(&ws);
    if (e && e != KV_E_NOSPEECH && !K.cancel) { set_state(KV_ST_ERROR); emit(KV_EV_ERROR, e, kv_err_reason(e), NULL, 0); }
}

/* ================= 会话线程 ================= */
static void test_run(void)
{
    kv_err_t e;
    if (K.cfg.set.mode == KV_MODE_REALTIME) {
        kv_ws_t ws; e = rt_connect(&ws); kv_ws_close(&ws);
    } else {
        tts_begin();
        tq_push("你好，我是 Kobi。", (int)strlen("你好，我是 Kobi。"));
        T.input_done = true;
        tts_wait();
        e = T.err;
        if (!e && !K.first_audio) e = KV_E_SERVER;     /* 没收到任何音频 */
    }
    emit(KV_EV_TEST, e, e ? kv_err_reason(e) : "OK", NULL, 0);
}
static void main_task(void *arg)
{
    (void)arg;
    if (!OS->audio_acquire(1500)) {
        set_state(KV_ST_ERROR);
        emit(K.test_only ? KV_EV_TEST : KV_EV_ERROR, KV_E_AUDIO, kv_err_reason(KV_E_AUDIO), NULL, 0);
    } else {
        if (K.test_only) test_run();
        else if (K.cfg.set.mode == KV_MODE_REALTIME) session_rt();
        else session_pipe();
        OS->audio_release();
    }
    wipe(K.cfg.ds_key, sizeof K.cfg.ds_key); wipe(K.cfg.chat_key, sizeof K.cfg.chat_key);
    while (K.player_on) OS->sleep_ms(20);
    if (K.state != KV_ST_ERROR) set_state(KV_ST_IDLE);
    else { K.state = KV_ST_IDLE; }
    K.running = false;
}
static kv_err_t launch(const kv_config_t *cfg, bool ptt, bool test)
{
    if (!OS || !K.mx || !K.ring_mem) return KV_E_MEM;
    const char *what;
    if (test) { if (!cfg->ds_key[0]) return KV_E_NOCFG; }     /* 测试只用百炼 Key（合成一句 / 建实时会话） */
    else if (kv_config_check(cfg, &what) != KV_OK) return KV_E_NOCFG;
    if (K.running) return KV_E_SERVER;
    K.cfg = *cfg; kv_settings_sanitize(&K.cfg.set);
    K.ptt = ptt; K.test_only = test;
    K.cancel = false; K.ptt_end = false; K.running = true; K.turn++;
    K.state = KV_ST_IDLE; set_state(KV_ST_CONNECTING);
    if (!OS->thread(main_task, NULL, 10240, 5, "kv_main")) { K.running = false; set_state(KV_ST_IDLE); return KV_E_MEM; }
    return KV_OK;
}
kv_err_t kv_start(const kv_config_t *cfg, bool push_to_talk) { return launch(cfg, push_to_talk, false); }
kv_err_t kv_test(const kv_config_t *cfg) { return launch(cfg, false, true); }
void kv_ptt_release(void) { K.ptt_end = true; }
void kv_interrupt(void) { if (K.running) { K.cancel = true; } }
void kv_stop(void) { kv_interrupt(); }

/* ================= 唤醒词线程 ================= */
static void wake_task(void *arg)
{
    (void)arg;
    int chunk = OS->wn_chunk ? OS->wn_chunk() : 0;
    int16_t *in = (int16_t *)malloc(480 * 2), *acc = (int16_t *)malloc((size_t)(chunk + 400) * 2);
    kv_rs_t rs = {0}; int na = 0;
    while (K.wake_on && in && acc && chunk > 0) {
        if (K.running) { OS->sleep_ms(200); na = 0; continue; }
        if (!OS->audio_acquire(30)) { OS->sleep_ms(100); continue; }
        int n = OS->mic_read(in, 480, 100);
        OS->audio_release();
        if (n <= 0) { OS->sleep_ms(50); continue; }
        na += kv_resample_24_16(&rs, in, n, acc + na);
        if (na >= chunk) {
            bool hit = OS->wn_feed(acc);
            memmove(acc, acc + chunk, (size_t)(na - chunk) * 2); na -= chunk;
            if (hit && !K.running) { emit(KV_EV_WAKE, KV_OK, kv_wake_word(), NULL, 0); na = 0; OS->sleep_ms(1500); }
        }
    }
    free(in); free(acc);
    K.wake_thread = false;
}
bool kv_wake_available(void) { return OS && OS->wn_chunk && OS->wn_chunk() > 0; }
const char *kv_wake_word(void) { return "你好小智"; }
void kv_wake_enable(bool on)
{
    K.wake_on = on && kv_wake_available();
    if (K.wake_on && !K.wake_thread) {
        K.wake_thread = true;
        if (!OS->thread(wake_task, NULL, 6144, 4, "kv_wake")) K.wake_thread = false;
    }
}
