/* kobi_voice 对话运行时：会话线程 + 合成线程 + 播放线程。
 *   三段式：Paraformer（WS）→ chat/completions（SSE，tools）→ CosyVoice（WS，按句流式）→ 环形缓冲 → 扬声器
 *   实时：Qwen-Omni-Realtime（WS，Manual 轮次）→ response.audio.delta → 环形缓冲 → 扬声器
 * 半双工：说话时不读麦克风（ESP32-C5 无 AEC），打断只能点屏/按键（kv_interrupt）。
 * 状态机思路（idle → listening → thinking → speaking → idle/再听）参考小智 AI（MIT），C 重新实现。 */
#include "kv_core.h"
#include "kprov.h"     /* r4.2：LLM / ASR / TTS 供应商适配器（纯逻辑，kobi_core） */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>

#define OS kv_os()
#define RATE 24000
#define MIC_CHUNK 2400             /* 100 ms */
#define RING_SAMPLES (RATE * 4)    /* 会话期间按需分配，满后沿用 TCP 背压 */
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
    char *say;
    volatile bool write_failed;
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
    if (K.say) {
        if (t != KV_EV_TEST) return;
        if (K.cancel) err = KV_OK;
        t = KV_EV_READ_DONE;
    }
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
    return K.mx && OS->big_alloc;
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
            if (K.write_failed) continue;
            if (OS->spk_write(buf,n) != n) { K.write_failed = true; continue; }
            if (!K.first_audio) { K.first_audio = true; set_state(KV_ST_SPEAKING); }

        } else if (drained) break;
        else OS->sleep_ms(10);
    }
    if (powered) { OS->sleep_ms(90); OS->spk_power(false); }
    K.player_on = false;
}
static void player_begin(void)
{
    OS->lock(K.mx);
    kv_ring_init(&K.ring, K.ring_mem, RING_SAMPLES, PREBUF);
    OS->unlock(K.mx);
    K.write_failed = K.first_audio = false;
    K.player_on = true;
    if (!OS->thread(player_task, NULL, 4096, 6, "kv_play")) { K.player_on = false; K.write_failed = true; }
}
/* 写入环形缓冲；满了等待（TCP 背压），取消时放弃 */
static void ring_push(const int16_t *pcm, int n)
{
    while (n > 0 && !K.cancel && K.player_on && !K.write_failed) {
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
static kv_err_t listen_stt_ds(bool ptt, char *out, size_t cap, bool *spoke)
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

/* r4.2：HTTP 整句识别（OpenAI 兼容 Whisper / 火山极速版）：本地 VAD 录完一句 → WAV → 一次 POST */
static void sp_cfg(kp_speech_cfg_t *c, const char *base, const char *model, const char *voice, const char *app)
{
    memset(c, 0, sizeof *c);
    snprintf(c->base, sizeof c->base, "%s", base); snprintf(c->model, sizeof c->model, "%s", model);
    snprintf(c->voice, sizeof c->voice, "%s", voice ? voice : ""); snprintf(c->app_id, sizeof c->app_id, "%s", app);
}
static kv_err_t err_from_ai(int e)
{
    switch (e) {
    case AE_NONE: return KV_OK;
    case AE_AUTH: return KV_E_AUTH;
    case AE_TIMEOUT: return KV_E_TIMEOUT;
    case AE_NET: case AE_CUT: return KV_E_NET;
    default: return KV_E_SERVER;
    }
}
static int sp_api(int v) { return v == KV_SP_DEEPSEEK ? KPA_DEEPSEEK : v == KV_SP_VOLC ? KPA_VOLC : KPA_OPENAI; }
typedef struct { char *b; size_t n, cap; bool over; } acc_t;
static void acc_data(const char *d, size_t n, void *ud)
{
    acc_t *a = (acc_t *)ud;
    if (a->over) return;
    if (a->n + n + 1 > a->cap) {
        size_t nc = a->cap ? a->cap * 2 : 4096; while (nc < a->n + n + 1) nc *= 2;
        if (nc > 4u * 1024 * 1024) { a->over = true; return; }
        char *x = (char *)realloc(a->b, nc); if (!x) { a->over = true; return; }
        a->b = x; a->cap = nc;
    }
    memcpy(a->b + a->n, d, n); a->n += n; a->b[a->n] = 0;
}
static void wav_hdr(uint8_t *h, uint32_t bytes)
{
    memcpy(h, "RIFF", 4); uint32_t v = bytes + 36; memcpy(h + 4, &v, 4); memcpy(h + 8, "WAVEfmt ", 8);
    v = 16; memcpy(h + 16, &v, 4); uint16_t w = 1; memcpy(h + 20, &w, 2); memcpy(h + 22, &w, 2);
    v = RATE; memcpy(h + 24, &v, 4); v = RATE * 2; memcpy(h + 28, &v, 4); w = 2; memcpy(h + 32, &w, 2); w = 16; memcpy(h + 34, &w, 2);
    memcpy(h + 36, "data", 4); memcpy(h + 40, &bytes, 4);
}
#define ASR_MAX_SAMPLES (RATE * 15)
static kv_err_t listen_stt_http(bool ptt, char *out, size_t cap, bool *spoke)
{
    out[0] = 0; *spoke = false;
    set_state(KV_ST_LISTENING);
    uint8_t *wav = (uint8_t *)OS->big_alloc(44 + ASR_MAX_SAMPLES * 2);
    if (!wav) return KV_E_MEM;
    int16_t *pcm = (int16_t *)(wav + 44); int ns = 0;
    kv_vad_t vad; kv_vad_init(&vad, 800, ptt ? 15000 : 6000, 15000);
    kv_err_t err = KV_OK; uint32_t lv_t = 0;
    while (!K.cancel && ns + MIC_CHUNK <= ASR_MAX_SAMPLES) {
        int n = OS->mic_read(pcm + ns, MIC_CHUNK, 300);
        if (n <= 0) { err = KV_E_AUDIO; break; }
        bool end = kv_vad_feed(&vad, pcm + ns, n, RATE);
        float lv = kv_rms(pcm + ns, n) / 6000.f;
        ns += n;
        if (OS->now_ms() - lv_t > 90) { lv_t = OS->now_ms(); emit(KV_EV_LEVEL, KV_OK, NULL, NULL, lv > 1 ? 1 : lv); }
        if (ptt) { if (K.ptt_end || vad.timeout) break; }
        else if (end) break;
    }
    *spoke = vad.speaking;
    if (!err && !K.cancel && !ptt && !*spoke) err = KV_E_NOSPEECH;
    if (!err && !K.cancel && ns < RATE / 5) err = KV_E_NOSPEECH;     /* 不到 0.2 秒：当没说 */
    if (!err && !K.cancel) {
        set_state(KV_ST_THINKING);
        wav_hdr(wav, (uint32_t)ns * 2);
        kp_speech_cfg_t c; sp_cfg(&c, K.cfg.asr_base, K.cfg.asr_model, NULL, K.cfg.asr_app);
        char uuid[37]; kv_uuid(uuid, OS->rand32);
        kp_req_t r;
        if (!kp_asr_request(sp_api(K.cfg.asr_api), &c, K.cfg.asr_key, wav, 44 + (size_t)ns * 2, K.cfg.lang_hint, uuid, &r)) err = KV_E_NOCFG;
        else {
            free(wav); wav = NULL; /* request owns its encoded body */
            acc_t a = {0}; char sh[24];
            int st = kv_http_post_ex(r.url, r.headers, r.body, r.body_len, r.first_ms, acc_data, &a, &K.cancel, "X-Api-Status-Code", sh, sizeof sh);
            kp_req_free(&r);
            if (K.cancel) err = KV_OK;
            else if (st == -2) err = KV_E_TIMEOUT;
            else if (st < 0) err = KV_E_NET;
            else {
                ai_err_t ae; char *t = kp_asr_parse(sp_api(K.cfg.asr_api), st, sh, a.b ? a.b : "", &ae);
                if (!t) err = err_from_ai(ae);
                else { snprintf(out, cap, "%s", t); free(t); if (!out[0]) err = KV_E_NOSPEECH; }
            }
            free(a.b);
        }
    }
    free(wav);
    return err;
}
static kv_err_t listen_stt(bool ptt, char *out, size_t cap, bool *spoke)
{
    return K.cfg.asr_api == KV_SP_DASHSCOPE ? listen_stt_ds(ptt, out, cap, spoke) : listen_stt_http(ptt, out, cap, spoke);
}

/* ================= 三段式：合成线程 ================= */
#define VQ_MAX 16
typedef struct {
    char *q[VQ_MAX]; int head, n;
    volatile bool input_done, done;
    volatile kv_err_t err;
    const char *fixed_text;      /* 测试按钮：固定一句 */
} tts_ctx_t;
static tts_ctx_t T;
static void vq_push(const char *s, int len)
{
    while (len > 0 && (s[0] == ' ' || s[0] == '\n')) { s++; len--; }
    if (len <= 0) return;
    char *x = (char *)malloc((size_t)len + 1); if (!x) return;
    memcpy(x, s, (size_t)len); x[len] = 0;
    OS->lock(K.mx);
    if (T.n < VQ_MAX) { T.q[(T.head + T.n) % VQ_MAX] = x; T.n++; x = NULL; }
    OS->unlock(K.mx);
    if (x) {   /* 队列满：等合成线程取走（文本比音频快，正常不会满） */
        while (!K.cancel && !T.done) { OS->sleep_ms(30); OS->lock(K.mx); if (T.n < VQ_MAX) { T.q[(T.head + T.n) % VQ_MAX] = x; T.n++; x = NULL; } OS->unlock(K.mx); if (!x) break; }
        free(x);
    }
}
static char *vq_pop(void)
{
    char *x = NULL;
    OS->lock(K.mx);
    if (T.n) { x = T.q[T.head]; T.head = (T.head + 1) % VQ_MAX; T.n--; }
    OS->unlock(K.mx);
    return x;
}
static void vq_clear(void) { char *x; while ((x = vq_pop())) free(x); }
static void tts_task_ds(void)
{
    char url[200], hdr[256], tid[37];
    ds_url(url, sizeof url, "/api-ws/v1/inference");
    auth_hdr(hdr, sizeof hdr, K.cfg.ds_key);
    kv_ws_t ws;
    int rc = kv_ws_connect(&ws, url, hdr, 8000);
    wipe(hdr, sizeof hdr);
    if (rc) { T.err = kv_tts_http_error(ws.http_status > 0 ? ws.http_status : rc); goto out; }
    kv_uuid(tid, OS->rand32);
    char *rt = kv_tts_run_task(tid, K.cfg.set.tts_model, K.cfg.set.tts_voice, RATE, 50, kv_tts_rate(K.cfg.set.tts_speed));
    kv_ws_send_text(&ws, rt); free(rt);
    kd_event_t ev;
    int w = dash_wait(&ws, KD_STARTED, 6000, &ev);
    if (w != KD_STARTED) { T.err = w == KD_FAILED ? KV_E_TTS_REJECTED : w == 0 ? KV_E_TTS_TIMEOUT : K.cancel ? KV_OK : KV_E_TTS_NET; goto close; }
    bool fin_sent = false;
    uint32_t last_rx = OS->now_ms(), last_tx = OS->now_ms();
    while (1) {
        if (K.cancel) {   /* 打断：finish-task + directive=cancel，服务端立刻 task-finished、不再出音频 */
            char *f = kv_dash_finish_task(tid, true); kv_ws_send_text(&ws, f); free(f);
            uint32_t t0 = OS->now_ms();
            while ((int)(OS->now_ms() - t0) < 600) { int op = kv_ws_recv(&ws, 100); if (op < 0) break; if (op == KV_WS_TEXT && kv_dash_parse((const char *)ws.msg, &ev) && ev.ev == KD_FINISHED) break; }
            break;
        }
        char *s = fin_sent ? NULL : vq_pop();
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
        if (op < 0 || op == KV_WS_CLOSE) { T.err = KV_E_TTS_CUT; break; }
        if (op == KV_WS_BIN) { ring_push((const int16_t *)ws.msg, (int)(ws.msg_len / 2)); last_rx = OS->now_ms(); }
        else if (op == KV_WS_TEXT && kv_dash_parse((const char *)ws.msg, &ev)) {
            last_rx = OS->now_ms();
            if (ev.ev == KD_FINISHED) break;
            if (ev.ev == KD_FAILED) { T.err = KV_E_TTS_REJECTED; logm("tts: task-failed"); break; }
        }
        if (fin_sent && (int)(OS->now_ms() - last_rx) > 15000) { T.err = KV_E_TTS_TIMEOUT; break; }
    }
close:
    kv_ws_close(&ws);
out:
    return;
}
/* r4.2：HTTP 按句合成（OpenAI 兼容 pcm 流 / 火山 base64 PCM），24 kHz 16 bit 单声道直接进环形缓冲 */
typedef struct { uint8_t odd; bool has_odd; } pcm_ctx_t;
static void pcm_data(const char *d, size_t n, void *ud)
{
    pcm_ctx_t *p = (pcm_ctx_t *)ud; const uint8_t *b = (const uint8_t *)d;
    if (p->has_odd && n) { int16_t v; uint8_t two[2] = {p->odd, b[0]}; memcpy(&v, two, 2); ring_push(&v, 1); b++; n--; p->has_odd = false; }
    size_t whole = n & ~(size_t)1;
    if (whole) {   /* 网络缓冲未必 2 字节对齐：复制成对齐的样本再写 */
        int16_t tmp[256]; size_t i = 0;
        while (i < whole) { size_t k = whole - i; if (k > sizeof tmp) k = sizeof tmp; memcpy(tmp, b + i, k); ring_push(tmp, (int)(k / 2)); i += k; }
    }
    if (n & 1) { p->odd = b[n - 1]; p->has_odd = true; }
}
/* 250 ms 小缓冲：短音频完整验证后再交给扬声器；长音频仍边收边播。 */
#define TTS_HOLD_BYTES (PREBUF * sizeof(int16_t))
typedef struct {
    kv_http_audio_t meta; pcm_ctx_t p; bool streamed;
    uint8_t *hold; size_t held, seen;
} tts_oa_t;
static void tts_oa_data(const char *d, size_t n, void *ud)
{
    tts_oa_t *o = ud;
    if (!o->seen && !kv_tts_pcm_media(o->meta.content_type)) return;
    o->seen += n;
    if (o->hold && !o->streamed && n <= TTS_HOLD_BYTES - o->held) {
        memcpy(o->hold + o->held, d, n); o->held += n; return;
    }
    if (!o->streamed && o->held) pcm_data((const char *)o->hold, o->held, &o->p);
    o->streamed = true;
    pcm_data(d, n, &o->p);
}
static kv_err_t tts_pcm_stream(const kp_req_t *r)
{
    uint8_t *hold = OS->big_alloc(TTS_HOLD_BYTES);
    kv_err_t err = KV_OK;
    for (int attempt = 0; attempt < 2 && !K.cancel; attempt++) {
        tts_oa_t o = {.hold = hold};
        int st = kv_http_post_audio(r->url, r->headers, r->body, r->body_len, r->first_ms, tts_oa_data, &o, &K.cancel, &o.meta);
        if (K.cancel) break;
        err = kv_tts_http_error(st);
        if (!err && !kv_tts_pcm_media(o.meta.content_type)) err = KV_E_TTS_FORMAT;
        else if (!err && o.seen < 2) err = KV_E_TTS_NO_AUDIO;
        else if (!err && (o.seen % 2)) err = KV_E_TTS_ALIGNMENT;
        if (!err && !o.streamed && o.held) pcm_data((const char *)hold, o.held, &o.p);
        /* 确认接收了有效响应、未给扬声器任何本句样本且确实提前断开：只补一次。
         * 格式/参数/鉴权错误不重试；已经播放的长句也不重复。 */
        if (!attempt && err == KV_E_TTS_CUT && o.meta.status == 200 && hold && o.held && !o.streamed) {
            OS->sleep_ms(150);
            continue;
        }
        break;
    }
    free(hold);
    return K.cancel ? KV_OK : err;
}
static kv_err_t tts_http_one(const char *text)
{
    kp_speech_cfg_t c; sp_cfg(&c, K.cfg.tts_base, K.cfg.tts_model, K.cfg.tts_voice, K.cfg.tts_app);
    char uuid[37]; kv_uuid(uuid, OS->rand32);
    kp_req_t r; int api = sp_api(K.cfg.tts_api);
    if (!kp_tts_request(api, &c, K.cfg.tts_key, text, kv_tts_rate(K.cfg.set.tts_speed), uuid, &r)) return KV_E_NOCFG;
    kv_err_t err = KV_OK;
    if (api == KPA_OPENAI || api == KPA_DEEPSEEK) {
        err = tts_pcm_stream(&r);
    } else {
        acc_t a = {0}; kv_http_audio_t meta;
        int st = kv_http_post_audio(r.url, r.headers, r.body, r.body_len, r.first_ms, acc_data, &a, &K.cancel, &meta);
        if (!K.cancel) {
            err = kv_tts_http_error(st);
            if (!err) {
                size_t n = 0; ai_err_t ae; uint8_t *pcm = kp_tts_volc_pcm(a.b ? a.b : "", &n, &ae);
                if (!pcm) err = ae == AE_AUTH ? KV_E_TTS_AUTH : KV_E_TTS_REJECTED;
                else if (n < 2) err = KV_E_TTS_NO_AUDIO;
                else if (n % 2) err = KV_E_TTS_ALIGNMENT;
                else { pcm_ctx_t pc = {0}; pcm_data((const char *)pcm, n, &pc); }
                free(pcm);
            }
        }
        free(a.b);
    }
    kp_req_free(&r);
    return err;
}
static void tts_task_http(void)
{
    while (!K.cancel) {
        char *s = vq_pop();
        if (!s && T.input_done) { s = vq_pop(); if (!s) break; }
        if (!s) { OS->sleep_ms(20); continue; }
        kv_err_t e = tts_http_one(s); free(s);
        if (e) { T.err = e; break; }
    }
}
static void tts_task(void *arg)
{
    (void)arg;
    if (K.cfg.tts_api == KV_SP_DASHSCOPE) tts_task_ds(); else tts_task_http();
    ring_end();
    T.done = true;
}
static bool tts_begin(void)
{
    vq_clear();
    T.head = T.n = 0; T.input_done = T.done = false; T.err = KV_OK;
    player_begin();
    if (!OS->thread(tts_task, NULL, 8192, 5, "kv_tts")) { T.done = true; T.err = KV_E_MEM; ring_end(); return false; }
    return true;
}
static void tts_wait(void)
{
    while (!T.done) OS->sleep_ms(20);
    player_wait(K.cancel ? 1000 : 120000);
    vq_clear();
}

/* ================= 三段式：对话（SSE + tools） ================= */
typedef struct {
    char *raw; size_t raw_len, capacity;
    bool exhausted;
    char emo[24]; bool emo_sent;
    int vis_said;              /* 可见文字中已送去合成的位置 */
    const char *visible;       /* Borrowed suffix of raw, valid until the next append. */
} gen_t;
static gen_t G;
static void gen_reset(void) { free(G.raw); memset(&G, 0, sizeof G); }

/* SSE and realtime transcript events share one growing allocation. The host
 * consumes the event synchronously. vq_push copies only completed sentences. */
static bool gen_append(const char *d)
{
    if (G.exhausted || !d || !*d) return false;
    size_t dl = strlen(d);
    if (dl > SIZE_MAX - G.raw_len - 1) { G.exhausted = true; return false; }
    size_t need = G.raw_len + dl + 1;
    if (need > G.capacity) {
        size_t cap = G.capacity ? G.capacity : 256;
        while (cap < need && cap <= SIZE_MAX / 2) cap *= 2;
        if (cap < need) cap = need;
        char *next = realloc(G.raw, cap);
        if (!next && cap != need) { cap = need; next = realloc(G.raw, cap); }
        if (!next) { G.exhausted = true; return false; }
        G.raw = next;
        G.capacity = cap;
    }
    G.visible = NULL;
    memcpy(G.raw + G.raw_len, d, dl + 1);
    G.raw_len += dl;
    const char *vis; bool pend; char emo[24];
    bool has = kv_strip_emo(G.raw, emo, sizeof emo, &vis, &pend);
    if (has && !G.emo_sent) {
        G.emo_sent = true;
        snprintf(G.emo, sizeof G.emo, "%s", emo);
        emit(KV_EV_EMOTION, KV_OK, G.emo, NULL, 0);
    }
    if (pend) return false;
    G.visible = vis;
    emit(KV_EV_AI_DELTA, KV_OK, G.visible, NULL, 0);
    return true;
}
static void on_content(const char *d, void *ud)
{
    (void)ud;
    if (!gen_append(d)) return;
    int e;
    while ((e = kv_sentence_cut(G.visible, G.vis_said, false)) > 0) { vq_push(G.visible + G.vis_said, e - G.vis_said); G.vis_said = e; }
}
static void llm_text(const char *d, void *ud) { (void)ud; on_content(d, NULL); }
static void llm_data(const char *d, size_t n, void *ud) { kp_stream_feed((kp_stream_t *)ud, d, n); }
static bool turn_tool_exec(const char *name, const char *args, char *out, size_t cap, void *ud)
{
    bool host_registry = *(const bool *)ud;
    return (host_registry || kv_tool_known(name)) && K.host.tool_exec && K.host.tool_exec(name, args, out, cap, K.host.ud);
}
static void voice_tool_note(const kp_tool_turn_t *turn, const char *why, bool speak)
{
    char note[256];
    kp_tool_turn_note(turn, why, note, sizeof note);
    if (!note[0]) return;
    if (speak) {
        if (G.visible && *G.visible) on_content("\n\n", NULL);
        on_content(note, NULL);
    } else {
        /* Discard an incomplete emotion tag before showing a local error. */
        if (!G.visible) G.raw_len = 0;
        if (G.visible && *G.visible) gen_append("\n\n");
        gen_append(note);
    }
}
static kv_err_t think_and_speak(const char *user_text, bool *audio_failure)
{
    *audio_failure = false;
    char *msgs = K.host.build_msgs ? K.host.build_msgs(user_text, K.host.ud) : NULL;
    if (!msgs) return KV_E_MEM;
    gen_reset();
    tts_begin();
    kv_err_t err = KV_OK;
    ai_prov_t p; memset(&p, 0, sizeof p);
    snprintf(p.preset, sizeof p.preset, "%s", K.cfg.chat_preset[0] ? K.cfg.chat_preset : "custom");
    snprintf(p.base, sizeof p.base, "%s", K.cfg.chat_base); snprintf(p.key, sizeof p.key, "%s", K.cfg.chat_key); snprintf(p.model, sizeof p.model, "%s", K.cfg.chat_model);
    char *tools = K.host.tools_json ? K.host.tools_json(K.host.ud) : NULL;
    bool host_registry = K.host.tools_json != NULL;
    const char *tj = host_registry ? (tools && strcmp(tools, "[]") ? tools : NULL) : kv_tools_openai();
    kp_tool_turn_t turn = {0};
    const char *note = NULL;
    bool final_text = false, retried_without_tools = false;
    int rounds = 0;
    while (!K.cancel) {
        size_t raw_before = G.raw_len;
        const char *allowed = rounds < KP_TOOL_ROUNDS ? tj : NULL;
        kp_req_t r;
        if (!kp_llm_request(&p, msgs, allowed, K.cfg.max_tokens, true, &r)) { err = KV_E_NOCFG; break; }
        kp_stream_t ks; kp_stream_init(&ks, r.api, llm_text, NULL, NULL);
        ks.capture_tool_reasoning = allowed && kp_llm_needs_tool_reasoning(p.base);
        int st = kv_http_post_ex(r.url, r.headers, r.body, r.body_len, r.first_ms, llm_data, &ks, &K.cancel, NULL, NULL, 0);
        kp_req_free(&r);
        kp_stream_end(&ks);
        if (G.exhausted) { err = KV_E_MEM; kp_stream_free(&ks); break; }
        if (K.cancel) { kp_stream_free(&ks); break; }
        if (st == -2) err = KV_E_TIMEOUT;
        else if (st < 0 && !(ks.done || ks.n_text || ks.n_tc)) err = KV_E_NET;
        else if (st >= 400) err = err_from_ai(kp_classify(st, ks.raw ? ks.raw : "", NULL, 0));
        else { int e = kp_stream_status(&ks); if (e) err = err_from_ai(e); }
        if (!rounds && !retried_without_tools && st >= 400 && allowed && kp_tools_unsupported(st, ks.raw ? ks.raw : "")) {
            err = KV_OK; tj = NULL; retried_without_tools = true; kp_stream_free(&ks); continue;
        }
        if (err) { kp_stream_free(&ks); break; }
        if (ks.n_tc == 0) {
            const char *tail = G.raw ? G.raw + raw_before : ""; char emo[24]; bool hold;
            kv_strip_emo(tail, emo, sizeof emo, &tail, &hold);
            while (isspace((unsigned char)*tail)) tail++;
            final_text = !hold && *tail;
            kp_stream_free(&ks); break;
        }
        if (!kp_tool_stream_safe(&ks)) { turn.failed++; kp_stream_free(&ks); break; }
        if (!allowed) {
            note = rounds >= KP_TOOL_ROUNDS ? "已到本轮工具调用上限，未执行额外操作。" : "工具未启用，未执行操作。";
            kp_stream_free(&ks);
            break;
        }
        const char *res[KP_TC_MAX] = {0};
        for (int i = 0; i < ks.n_tc && !K.cancel; i++) {
            kp_tc_t *tc = &ks.tc[i]; bool attempted;
            res[i] = kp_tool_turn_call(&turn, ks.api == KPA_GEMINI ? NULL : tc->id, tc->name, tc->args,
                                       turn_tool_exec, &host_registry, &attempted);
            if (attempted) emit(KV_EV_TOOL, KV_OK, tc->name, res[i], 0);
        }
        if (K.cancel || turn.pending || turn.failed || turn.uncertain) { kp_stream_free(&ks); break; }
        char *next = kp_msgs_add_tools(msgs, &ks, res);
        kp_stream_free(&ks);
        if (!next) { err = KV_E_MEM; break; }
        free(msgs); msgs = next; rounds++;
        if (rounds == KP_TOOL_ROUNDS) {
            next = kp_msgs_add_text(msgs, "user", "请只根据已经返回的工具结果用自然语言总结，不要再次调用工具。");
            if (!next) { err = KV_E_MEM; break; }
            free(msgs); msgs = next;
        }
    }
    bool record_tool_result = turn.n && (K.cancel || err);
    if (K.cancel && turn.n) note = "对话已中断，已经提交的工具不会自动重试。";
    else if (!note && err && turn.n) note = "模型未能生成后续回复，以下是已收到的工具结果。";
    else if (!note && !final_text && turn.n && !turn.pending && !turn.failed && !turn.uncertain) note = "模型没有给出后续回复。";
    if (note || turn.pending || turn.failed || turn.uncertain) voice_tool_note(&turn, note, !K.cancel);
    kp_tool_turn_clear(&turn);
    wipe(p.key, sizeof p.key);
    free(tools);
    free(msgs);
    if (!K.cancel && G.visible) {
        int n = (int)strlen(G.visible);
        if (G.vis_said < n) vq_push(G.visible + G.vis_said, n - G.vis_said);
    }
    T.input_done = true;
    tts_wait();
    kv_err_t speech = T.err;
    if (!speech && K.write_failed) speech = KV_E_AUDIO;
    if (!speech && !K.first_audio && G.visible && *G.visible) speech = KV_E_TTS_NO_AUDIO;
    *audio_failure = !K.cancel && ((!err && speech) || record_tool_result) && G.visible && *G.visible;
    if (!err && !K.cancel) err = speech;
    if (G.exhausted && !K.cancel) err = KV_E_MEM;
    emit(KV_EV_AI_DONE, K.cancel ? KV_E_NET : err, G.visible ? G.visible : "", record_tool_result ? "tool_result" : K.cancel ? "cut" : *audio_failure ? "tts" : NULL, 0);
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
        bool audio_failure;
        e = think_and_speak(text, &audio_failure);
        if (K.cancel) break;
        if (e) {
            set_state(KV_ST_ERROR);
            if (!audio_failure) emit(KV_EV_ERROR, e, kv_err_reason(e), NULL, 0);
            return;
        }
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
    char *ht = K.host.tools_json ? K.host.tools_json(K.host.ud) : NULL;
    char *su = kv_rt_session_update(&K.cfg, ht ? ht : kv_tools_realtime());
    free(ht);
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
    char call_ids[KV_TC_MAX][64]; const char *outs[KV_TC_MAX] = {0}; int ntool = 0, tool_rounds = 0;
    kp_tool_turn_t turn = {0};
    bool host_registry = K.host.tools_json != NULL, local_note = false;
    const char *note = NULL;
    size_t reply_started_at = 0;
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
        case KR_TRANSCRIPT_DELTA: case KR_TEXT_DELTA:
            if (e.text) gen_append(e.text);
            if (G.exhausted) err = KV_E_MEM;
            break;
        case KR_FUNC_DONE:
            if (ntool >= KV_TC_MAX) { note = "已到本轮工具调用上限，未执行额外操作。"; break; }
            if (!e.call_id[0]) { turn.failed++; break; }
            snprintf(call_ids[ntool], 64, "%s", e.call_id);
            if (tool_rounds >= KP_TOOL_ROUNDS) {
                note = "已到本轮工具调用上限，未执行额外操作。";
                outs[ntool++] = "{\"ok\":false,\"error\":\"tool_limit\"}";
                break;
            }
            bool attempted;
            outs[ntool] = kp_tool_turn_call(&turn, e.call_id, e.name, e.args, turn_tool_exec, &host_registry, &attempted);
            if (attempted) emit(KV_EV_TOOL, KV_OK, e.name, outs[ntool], 0);
            ntool++;
            break;
        case KR_RESP_DONE:
            if (ntool) {
                for (int i = 0; i < ntool; i++) {
                    char *o = kv_rt_tool_output(call_ids[i], outs[i] ? outs[i] : "{}");
                    if (!o || kv_ws_send_text(ws, o) < 0) err = KV_E_NET;
                    free(o);
                }
                ntool = 0;
                if (err || note || turn.pending || turn.failed || turn.uncertain) { kv_rt_event_free(&e); goto done; }
                tool_rounds++;
                reply_started_at = G.raw_len;
                c = kv_rt_simple("response.create");
                if (!c || kv_ws_send_text(ws, c) < 0) err = KV_E_NET;
                free(c);
            } else { kv_rt_event_free(&e); goto done; }
            break;
        default: break;
        }
        kv_rt_event_free(&e);
        if (err) break;
    }
done:
    if (K.cancel && turn.n) note = "对话已中断，已经提交的工具不会自动重试。";
    else if (err && turn.n && !note) note = "模型未能生成后续回复，以下是已收到的工具结果。";
    else if (turn.n && !note && !turn.pending && !turn.failed && !turn.uncertain && G.raw_len == reply_started_at) note = "模型没有给出后续回复。";
    local_note = note || turn.pending || turn.failed || turn.uncertain;
    bool record = turn.n && (K.cancel || err);
    if (local_note) voice_tool_note(&turn, note, false);
    kp_tool_turn_clear(&turn);
    ring_end();
    player_wait(K.cancel ? 1000 : 120000);
    if (!K.cancel && !err && K.write_failed) err = KV_E_AUDIO;
    if (!K.cancel && !err && !local_note && !K.first_audio && G.visible && *G.visible) err = KV_E_SERVER;
    if (G.exhausted && !K.cancel) err = KV_E_MEM;
    emit(KV_EV_AI_DONE, K.cancel ? KV_E_NET : err, G.visible ? G.visible : "", record ? "tool_result" : K.cancel ? "cut" : NULL, 0);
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
        const char *p = K.say ? K.say : "你好，我是 Kobi。";
        while (*p && !K.cancel && !T.done) {
            int n = (int)strlen(p);
            if (n > 360) {
                n = 360;
                while (n && ((unsigned char)p[n] & 192) == 128) n--;
                if (!n) break;
            }
            vq_push(p,n); p += n;
        }
        T.input_done = true;
        tts_wait();
        e = K.write_failed ? KV_E_AUDIO : T.err;
        if (!e && !K.cancel && !K.first_audio) e = KV_E_TTS_NO_AUDIO;
    }
    emit(KV_EV_TEST, e, e ? kv_err_reason(e) : "OK", NULL, 0);
}
static void main_task(void *arg)
{
    (void)arg;
    bool owns_audio = OS->audio_acquire(1500);
    if (!owns_audio) {
        set_state(KV_ST_ERROR);
        /* emit() maps TEST to READ_DONE for standalone reading. Passing
         * READ_DONE here instead would be filtered out and leave the UI stuck. */
        emit(K.test_only ? KV_EV_TEST : KV_EV_ERROR, KV_E_AUDIO, kv_err_reason(KV_E_AUDIO), NULL, 0);
    } else {
        if (K.test_only) test_run();
        else if (K.cfg.set.mode == KV_MODE_REALTIME) session_rt();
        else session_pipe();
    }
    wipe(K.cfg.ds_key, sizeof K.cfg.ds_key); wipe(K.cfg.chat_key, sizeof K.cfg.chat_key); wipe(K.cfg.asr_key, sizeof K.cfg.asr_key); wipe(K.cfg.tts_key, sizeof K.cfg.tts_key);
    /* Never hand off the codec while the old player can still turn off
     * the amplifier. Keep the ring alive until playback actually exits. */
    while (K.player_on) OS->sleep_ms(20);
    if (owns_audio) OS->audio_release();
    if (K.state != KV_ST_ERROR) set_state(KV_ST_IDLE);
    else { K.state = KV_ST_IDLE; }
    free(K.say); K.say = NULL;
    free(K.ring_mem); K.ring_mem = NULL;
    K.running = false;
}
static kv_err_t launch(const kv_config_t *cfg, bool ptt, bool test, const char *say)
{
    if (!OS || !K.mx || !OS->big_alloc) return KV_E_MEM;
    const char *what;
    if (test) { if (cfg->set.mode == KV_MODE_PIPE && cfg->tts_api != KV_SP_DASHSCOPE ? !cfg->tts_key[0] : !cfg->ds_key[0]) return KV_E_NOCFG; }     /* 测试：合成一句（当前 TTS 供应商的 Key）/ 建实时会话（百炼 Key） */
    else if (kv_config_check(cfg, &what) != KV_OK) return KV_E_NOCFG;
    if (K.running) return test && cfg->set.mode == KV_MODE_PIPE ? KV_E_TTS_LOCAL_BUSY : KV_E_SERVER;
    if (say && !(K.say = strdup(say))) return KV_E_MEM;
    K.ring_mem = OS->big_alloc(RING_SAMPLES * sizeof(int16_t));
    if (!K.ring_mem) { free(K.say); K.say = NULL; return KV_E_MEM; }
    K.cfg = *cfg; kv_settings_sanitize(&K.cfg.set);
    K.ptt = ptt; K.test_only = test;
    K.cancel = false; K.ptt_end = false; K.running = true; K.turn++;
    K.state = KV_ST_IDLE; set_state(KV_ST_CONNECTING);
    if (!OS->thread(main_task, NULL, 10240, 5, "kv_main")) { set_state(KV_ST_IDLE); free(K.say); K.say = NULL; wipe((char *)&K.cfg,sizeof K.cfg); free(K.ring_mem); K.ring_mem = NULL; K.running = false; return KV_E_MEM; }
    return KV_OK;
}
kv_err_t kv_start(const kv_config_t *cfg, bool push_to_talk) { return launch(cfg, push_to_talk, false, NULL); }
kv_err_t kv_test(const kv_config_t *cfg) { return launch(cfg, false, true, NULL); }
kv_err_t kv_say(const kv_config_t *cfg,const char *text)
{
    if (!text || !*text || cfg->set.mode != KV_MODE_PIPE) return KV_E_NOCFG;
    return launch(cfg,false,true,text);
}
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
