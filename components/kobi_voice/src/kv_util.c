/* kobi_voice 工具：Base64、SHA-1、URL、UUID、重采样、能量 VAD、播放环形缓冲、分句、情绪标记、状态机、设置默认值 */
#include "kv_core.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <ctype.h>

static const kv_os_t *s_os;
void kv_set_os(const kv_os_t *os) { s_os = os; }
const kv_os_t *kv_os(void) { return s_os; }

/* ---------------- 选项（以百炼文档为准，见 docs/VOICE-r4.md） ---------------- */
const kv_opt_t KV_STT_MODELS[] = {{"paraformer-realtime-v2", "Paraformer 实时 v2"}};
const int KV_STT_MODEL_N = 1;
const kv_opt_t KV_TTS_MODELS[] = {{"cosyvoice-v3-flash", "CosyVoice v3 Flash"}};
const int KV_TTS_MODEL_N = 1;
/* cosyvoice-v3-flash 系统音色（CosyVoice 音色列表，华北2（北京）可用） */
const kv_opt_t KV_TTS_VOICES[] = {
    {"longxiaochun_v3", "龙小淳"}, {"longanhuan_v3", "龙安欢"}, {"longhuhu_v3", "龙呼呼"},
    {"longanyun_v3", "龙安昀"}, {"longwan_v3", "龙婉"}, {"longanlang_v3", "龙安朗"},
};
const int KV_TTS_VOICE_N = sizeof KV_TTS_VOICES / sizeof KV_TTS_VOICES[0];
const kv_opt_t KV_RT_MODELS[] = {{"qwen3.5-omni-flash-realtime", "Omni Flash"}, {"qwen3.5-omni-plus-realtime", "Omni Plus"}};
const int KV_RT_MODEL_N = 2;
/* Qwen3.5-Omni 系列音色（音色列表） */
const kv_opt_t KV_RT_VOICES[] = {{"Tina", "甜甜"}, {"Serena", "苏瑶"}, {"Momo", "茉兔"}, {"Maia", "四月"}, {"Raymond", "林川野"}, {"Evan", "江晨"}};
const int KV_RT_VOICE_N = sizeof KV_RT_VOICES / sizeof KV_RT_VOICES[0];

static void cpy(char *d, size_t cap, const char *s) { if (cap) snprintf(d, cap, "%s", s ? s : ""); }
void kv_settings_defaults(kv_settings_t *s)
{
    memset(s, 0, sizeof *s);
    s->mode = KV_MODE_PIPE;
    cpy(s->stt_model, sizeof s->stt_model, KV_STT_MODELS[0].id);
    cpy(s->tts_model, sizeof s->tts_model, KV_TTS_MODELS[0].id);
    cpy(s->tts_voice, sizeof s->tts_voice, KV_TTS_VOICES[0].id);
    cpy(s->rt_model, sizeof s->rt_model, KV_RT_MODELS[0].id);
    cpy(s->rt_voice, sizeof s->rt_voice, KV_RT_VOICES[0].id);
    cpy(s->ds_host, sizeof s->ds_host, "dashscope.aliyuncs.com");
    s->wake = false;
    s->tts_speed = 50;
    s->continuous = true;
}
static bool host_ok(const char *h)
{
    if (!*h || strlen(h) > 90) return false;
    if (!strncmp(h, "ws://", 5)) h += 5; else if (!strncmp(h, "wss://", 6)) h += 6;   /* 完整前缀：本地 mock / 自定义端口 */
    if (!*h) return false;
    for (const char *p = h; *p; p++) if (!(isalnum((unsigned char)*p) || *p == '.' || *p == '-' || *p == ':')) return false;
    return true;
}
void kv_settings_sanitize(kv_settings_t *s)
{
    kv_settings_t d; kv_settings_defaults(&d);
    if (s->mode != KV_MODE_PIPE && s->mode != KV_MODE_REALTIME) s->mode = d.mode;
    if (!s->stt_model[0]) cpy(s->stt_model, sizeof s->stt_model, d.stt_model);
    if (!s->tts_model[0]) cpy(s->tts_model, sizeof s->tts_model, d.tts_model);
    if (!s->tts_voice[0]) cpy(s->tts_voice, sizeof s->tts_voice, d.tts_voice);
    if (!s->rt_model[0]) cpy(s->rt_model, sizeof s->rt_model, d.rt_model);
    if (!s->rt_voice[0]) cpy(s->rt_voice, sizeof s->rt_voice, d.rt_voice);
    if (!host_ok(s->ds_host)) cpy(s->ds_host, sizeof s->ds_host, d.ds_host);
    if (s->tts_speed < 0 || s->tts_speed > 100) s->tts_speed = d.tts_speed;
}
kv_err_t kv_config_check(const kv_config_t *c, const char **what)
{
    const char *w = NULL;
    /* r4.2：只有用到 DashScope（实时模式，或三段式里识别/合成选了 dashscope）才需要百炼 Key */
    bool need_ds = c->set.mode != KV_MODE_PIPE || c->asr_api == KV_SP_DASHSCOPE || c->tts_api == KV_SP_DASHSCOPE;
    if (need_ds && !c->ds_key[0]) w = "DashScope Key";
    else if (c->set.mode == KV_MODE_PIPE) {
        if (!c->chat_base[0] || !c->chat_key[0] || !c->chat_model[0]) w = "chat";
        else if (c->asr_api == KV_SP_DASHSCOPE && !c->set.stt_model[0]) w = "stt";
        else if (c->tts_api == KV_SP_DASHSCOPE && (!c->set.tts_model[0] || !c->set.tts_voice[0])) w = "tts";
        else if (c->asr_api != KV_SP_DASHSCOPE && (!c->asr_key[0] || (c->asr_api == KV_SP_VOLC && !c->asr_app[0]) || (c->asr_api == KV_SP_OPENAI && (!c->asr_base[0] || !c->asr_model[0])))) w = "stt";
        else if (c->tts_api != KV_SP_DASHSCOPE && (!c->tts_key[0] || (c->tts_api == KV_SP_VOLC && !c->tts_app[0]) || (c->tts_api == KV_SP_OPENAI && (!c->tts_base[0] || !c->tts_model[0])))) w = "tts";
    } else if (!c->set.rt_model[0]) w = "realtime model";
    if (what) *what = w;
    return w ? KV_E_NOCFG : KV_OK;
}

/* ---------------- Base64 ---------------- */
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
size_t kv_b64_enc_len(size_t n) { return (n + 2) / 3 * 4; }
size_t kv_b64_encode(const uint8_t *in, size_t n, char *out)
{
    size_t o = 0, i = 0;
    for (; i + 2 < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (uint32_t)in[i + 1] << 8 | in[i + 2];
        out[o++] = B64[v >> 18]; out[o++] = B64[(v >> 12) & 63]; out[o++] = B64[(v >> 6) & 63]; out[o++] = B64[v & 63];
    }
    if (i < n) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0);
        out[o++] = B64[v >> 18]; out[o++] = B64[(v >> 12) & 63];
        out[o++] = i + 1 < n ? B64[(v >> 6) & 63] : '='; out[o++] = '=';
    }
    out[o] = 0;
    return o;
}
static int b64v(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}
long kv_b64_decode(const char *in, size_t n, uint8_t *out, size_t cap)
{
    uint32_t acc = 0; int bits = 0; size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        int c = (unsigned char)in[i];
        if (c == '=') break;
        if (c == '\n' || c == '\r' || c == ' ') continue;
        int v = b64v(c); if (v < 0) return -1;
        acc = acc << 6 | (uint32_t)v; bits += 6;
        if (bits >= 8) { bits -= 8; if (o >= cap) return -2; out[o++] = (uint8_t)(acc >> bits); }
    }
    return (long)o;
}

/* ---------------- SHA-1（握手校验 Sec-WebSocket-Accept） ---------------- */
#define ROL(v, b) (((v) << (b)) | ((v) >> (32 - (b))))
static void sha1_block(uint32_t h[5], const uint8_t *p)
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 80; i++) w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6; }
        uint32_t t = ROL(a, 5) + f + e + k + w[i];
        e = d; d = c; c = ROL(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}
void kv_sha1(const uint8_t *data, size_t len, uint8_t out[20])
{
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    size_t i = 0;
    for (; i + 64 <= len; i += 64) sha1_block(h, data + i);
    uint8_t tail[128] = {0}; size_t r = len - i;
    memcpy(tail, data + i, r); tail[r] = 0x80;
    size_t tl = r + 1 + 8 <= 64 ? 64 : 128;
    uint64_t bits = (uint64_t)len * 8;
    for (int k = 0; k < 8; k++) tail[tl - 1 - k] = (uint8_t)(bits >> (8 * k));
    sha1_block(h, tail); if (tl == 128) sha1_block(h, tail + 64);
    for (int k = 0; k < 5; k++) { out[k * 4] = (uint8_t)(h[k] >> 24); out[k * 4 + 1] = (uint8_t)(h[k] >> 16); out[k * 4 + 2] = (uint8_t)(h[k] >> 8); out[k * 4 + 3] = (uint8_t)h[k]; }
}

/* ---------------- URL / UUID ---------------- */
bool kv_url_parse(const char *url, kv_url_t *u)
{
    memset(u, 0, sizeof *u);
    const char *p;
    if (!strncmp(url, "wss://", 6)) { u->tls = true; u->port = 443; p = url + 6; }
    else if (!strncmp(url, "https://", 8)) { u->tls = true; u->port = 443; p = url + 8; }
    else if (!strncmp(url, "ws://", 5)) { u->port = 80; p = url + 5; }
    else if (!strncmp(url, "http://", 7)) { u->port = 80; p = url + 7; }
    else return false;
    const char *slash = strchr(p, '/');
    size_t hl = slash ? (size_t)(slash - p) : strlen(p);
    if (!hl || hl >= sizeof u->host) return false;
    memcpy(u->host, p, hl); u->host[hl] = 0;
    char *colon = strrchr(u->host, ':');
    if (colon) { u->port = atoi(colon + 1); *colon = 0; if (u->port <= 0 || u->port > 65535 || !u->host[0]) return false; }
    snprintf(u->path, sizeof u->path, "%s", slash ? slash : "/");
    return true;
}
void kv_uuid(char out[37], uint32_t (*rnd)(void))
{
    uint8_t b[16];
    for (int i = 0; i < 16; i += 4) { uint32_t r = rnd(); memcpy(b + i, &r, 4); }
    b[6] = (b[6] & 0x0F) | 0x40; b[8] = (b[8] & 0x3F) | 0x80;
    snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}
void kv_task_id(char out[33], uint32_t (*rnd)(void))
{
    for (int i = 0; i < 4; i++) snprintf(out + i * 8, 9, "%08x", (unsigned)rnd());
}

/* ---------------- 24k → 16k：每 3 个输入出 2 个（线性插值 + 3 点平滑做低通） ---------------- */
int kv_resample_24_16(kv_rs_t *st, const int16_t *in, int n, int16_t *out)
{
    /* 每组 3 个输入 (a,b,c) 输出 2 个：f(a)、(f(b)+f(c))/2；f 为 [1 2 1]/4 低通（因果，延迟 1 个样本） */
    int o = 0;
    for (int i = 0; i < n; i++) {
        int32_t f = ((int32_t)st->hist[0] + 2 * st->hist[1] + in[i]) / 4;
        if (st->phase == 0) out[o++] = (int16_t)f;
        else if (st->phase == 1) st->keep = (int16_t)f;
        else out[o++] = (int16_t)((st->keep + f) / 2);
        st->phase = (st->phase + 1) % 3;
        st->hist[0] = st->hist[1]; st->hist[1] = in[i];
    }
    return o;
}

/* ---------------- 能量 VAD ---------------- */
void kv_vad_init(kv_vad_t *v, int silence_ms, int nospeech_ms, int max_ms)
{
    memset(v, 0, sizeof *v);
    v->silence_ms = silence_ms; v->nospeech_ms = nospeech_ms; v->max_ms = max_ms;
    v->thr_on = 900; v->thr_off = 500; v->noise = 200;
}
float kv_rms(const int16_t *pcm, int n)
{
    if (n <= 0) return 0;
    double e = 0; for (int i = 0; i < n; i++) e += (double)pcm[i] * pcm[i];
    return (float)sqrt(e / n);
}
bool kv_vad_feed(kv_vad_t *v, const int16_t *pcm, int n, int rate)
{
    if (v->ended || v->timeout || v->nospeech) return true;
    int ms = n * 1000 / (rate > 0 ? rate : 24000);
    float r = kv_rms(pcm, n);
    if (!v->speaking && r < v->thr_on) v->noise = v->noise * .95f + r * .05f;   /* 噪声底慢跟 */
    float on = fmaxf(v->thr_on, v->noise * 3.f), off = fmaxf(v->thr_off, v->noise * 2.f);
    v->t_ms += ms;
    if (r >= on) { v->voiced_ms += ms; v->quiet_ms = 0; if (v->voiced_ms >= 120) v->speaking = true; }
    else if (r < off) { v->quiet_ms += ms; if (!v->speaking) v->voiced_ms = 0; }
    if (v->speaking && v->quiet_ms >= v->silence_ms) v->ended = true;
    else if (!v->speaking && v->t_ms >= v->nospeech_ms) v->nospeech = true;
    else if (v->t_ms >= v->max_ms) { v->timeout = true; if (v->speaking) v->ended = true; }
    return v->ended || v->timeout || v->nospeech;
}

/* ---------------- 播放环形缓冲 ---------------- */
void kv_ring_init(kv_ring_t *r, int16_t *mem, int cap, int prebuf)
{
    memset(r, 0, sizeof *r); r->buf = mem; r->cap = cap; r->prebuf = prebuf < cap ? prebuf : cap / 2;
}
int kv_ring_write(kv_ring_t *r, const int16_t *pcm, int n)
{
    int room = r->cap - r->count, k = n < room ? n : room;
    if (k < n) r->overflows++;
    for (int i = 0; i < k; i++) { r->buf[r->head] = pcm[i]; r->head = (r->head + 1) % r->cap; }
    r->count += k; r->total_in += (uint32_t)k;
    if (k > 0) r->eos = false;
    return k;
}
int kv_ring_read(kv_ring_t *r, int16_t *out, int n)
{
    if (!r->started) { if (r->count >= r->prebuf || (r->eos && r->count > 0)) r->started = true; else return 0; }
    if (r->count == 0) { if (!r->eos) r->underruns++; r->started = r->eos ? r->started : false; return 0; }
    int k = n < r->count ? n : r->count;
    for (int i = 0; i < k; i++) { out[i] = r->buf[r->tail]; r->tail = (r->tail + 1) % r->cap; }
    r->count -= k; r->total_out += (uint32_t)k;
    return k;
}
void kv_ring_flush(kv_ring_t *r) { r->head = r->tail = r->count = 0; r->started = false; r->eos = true; }
void kv_ring_eos(kv_ring_t *r) { r->eos = true; }
bool kv_ring_drained(const kv_ring_t *r) { return r->eos && r->count == 0; }

/* ---------------- 分句（UTF-8；中文标点 + 英文 .!? 后跟空白） ---------------- */
int kv_sentence_cut(const char *t, int from, bool force)
{
    int n = (int)strlen(t);
    if (from >= n) return -1;
    static const char *const P[] = {"。", "！", "？", "；", "…", "\n", "!", "?", ";", NULL};
    int best = -1;
    for (int i = from; i < n; i++) {
        for (int k = 0; P[k]; k++) {
            int l = (int)strlen(P[k]);
            if (!strncmp(t + i, P[k], (size_t)l)) {
                if (l == 1 && (P[k][0] == '!' || P[k][0] == '?' || P[k][0] == ';') && i + 1 < n && !isspace((unsigned char)t[i + 1]) && (unsigned char)t[i + 1] < 0x80) continue;
                best = i + l; break;
            }
        }
        if (best < 0 && t[i] == '.' && i + 1 < n && isspace((unsigned char)t[i + 1]) && i > from && !isdigit((unsigned char)t[i - 1])) best = i + 1;
        if (best >= 0) {
            while (best < n && (t[best] == ' ' || !strncmp(t + best, "”", 3) || !strncmp(t + best, "」", 3))) best += t[best] == ' ' ? 1 : 3;
            /* 太短的句子（< 4 字节可见内容）并入下一句，减少 TTS 往返 */
            if (best - from < 4 && !force) { from = best; i = best - 1; best = -1; continue; }
            return best;
        }
    }
    /* 一句过长（> 120 字节）在逗号处切 */
    if (n - from > 120) {
        for (int i = from + 60; i < n; i++) if (!strncmp(t + i, "，", 3) || t[i] == ',') return i + (t[i] == ',' ? 1 : 3);
    }
    return force ? n : -1;
}

bool kv_strip_emo(const char *raw, char *emo, size_t cap, const char **visible, bool *pending)
{
    const char *p = raw; while (*p == ' ' || *p == '\n') p++;
    *pending = false; *visible = raw; if (cap) emo[0] = 0;
    if (*p != '[') return false;
    const char *pre = "[emo:"; size_t i = 0;
    while (p[i] && pre[i] && p[i] == pre[i]) i++;
    if (!p[i] && pre[i]) { *pending = true; *visible = p + i; return false; }   /* 前缀还没收全 */
    if (pre[i]) return false;
    const char *e = strchr(p + 5, ']');
    if (!e) { *pending = (strlen(p) < 24); *visible = *pending ? p + strlen(p) : raw; return false; }
    size_t l = (size_t)(e - (p + 5)); if (l >= cap) l = cap - 1;
    memcpy(emo, p + 5, l); emo[l] = 0;
    e++; while (*e == ' ' || *e == '\n') e++;
    *visible = e;
    return true;
}

/* ---------------- 错误文本 ---------------- */
const char *kv_err_text(kv_err_t e) { return e == KV_E_NOCFG ? "未配置" : e == KV_E_NOSPEECH ? "没听清" : e == KV_OK ? "" : "错误"; }
const char *kv_err_reason(kv_err_t e)
{
    switch (e) {
    case KV_OK: return "";
    case KV_E_NOCFG: return "请在 设置 › AI 服务 › 语音服务 › 语音对话 里配置";
    case KV_E_AUTH: return "Key 无效或无权限";
    case KV_E_NET: return "网络不通或连接断开";
    case KV_E_TIMEOUT: return "服务响应超时";
    case KV_E_SERVER: return "服务端返回错误";
    case KV_E_AUDIO: return "麦克风或扬声器不可用";
    case KV_E_NOSPEECH: return "没听清，请再说一次";
    case KV_E_MEM: return "内存不足";
    case KV_E_TTS_REQUEST: return "语音合成请求被拒绝（400/422），检查音色或换一段文字";
    case KV_E_TTS_QUOTA: return "语音合成余额或额度不足（402）";
    case KV_E_TTS_ROUTE: return "找不到语音合成接口（404/405），检查服务地址";
    case KV_E_TTS_RATE: return "语音合成请求太频繁（429），稍后重试";
    case KV_E_TTS_BUSY: return "语音合成服务暂时繁忙（503），稍后重试";
    case KV_E_TTS_TIMEOUT: return "语音合成响应超时，稍后重试";
    case KV_E_TTS_NO_AUDIO: return "语音合成没有返回有效音频";
    case KV_E_TTS_CUT: return "语音合成在完整接收前断开，请重试";
    case KV_E_TTS_FRAME: return "语音合成响应的传输格式无效";
    case KV_E_TTS_ALIGNMENT: return "语音合成收到不完整的 PCM 采样";
    case KV_E_TTS_LIMIT: return "诊断响应超过设备缓存上限";
    case KV_E_TTS_REJECTED: return "语音合成服务拒绝请求，检查模型、音色和权限";
    case KV_E_TTS_FORMAT: return "语音合成返回的不是 PCM 音频";
    case KV_E_TTS_AUTH: return "语音合成鉴权失败，检查 API Key 和权限";
    case KV_E_TTS_NET: return "连接不到语音合成服务，请检查网络";
    case KV_E_TTS_LOCAL_BUSY: return "Kobi 正在使用语音，结束当前对话后再试听";
    }
    return "";
}

kv_err_t kv_tts_http_error(int st)
{
    switch (st) {
    case 200: return KV_OK;
    case 400: case 422: return KV_E_TTS_REQUEST;
    case 401: case 403: return KV_E_TTS_AUTH;
    case 402: return KV_E_TTS_QUOTA;
    case 404: case 405: return KV_E_TTS_ROUTE;
    case 429: return KV_E_TTS_RATE;
    case 503: return KV_E_TTS_BUSY;
    case -2: case 408: case 504: return KV_E_TTS_TIMEOUT;
    case KV_HTTP_INCOMPLETE: return KV_E_TTS_CUT;
    case KV_HTTP_BAD_FRAME: return KV_E_TTS_FRAME;
    case KV_HTTP_LIMIT: return KV_E_TTS_LIMIT;
    case 204: return KV_E_TTS_NO_AUDIO;
    default: return st <= 0 ? KV_E_TTS_NET : KV_E_TTS_REJECTED;
    }
}
const char *kv_tts_error_code(kv_err_t e)
{
    switch (e) {
    case KV_OK: return "ok";
    case KV_E_AUTH: case KV_E_TTS_AUTH: return "auth";
    case KV_E_TTS_QUOTA: return "quota";
    case KV_E_TTS_RATE: return "rate_limit";
    case KV_E_TTS_BUSY: return "busy";
    case KV_E_TIMEOUT: case KV_E_TTS_TIMEOUT: return "timeout";
    case KV_E_NET: case KV_E_TTS_NET: return "network";
    case KV_E_TTS_REQUEST: return "invalid_request";
    case KV_E_TTS_ROUTE: return "endpoint";
    case KV_E_TTS_CUT: return "cut";
    case KV_E_TTS_FRAME: return "bad_frame";
    case KV_E_TTS_ALIGNMENT: return "pcm_alignment";
    case KV_E_TTS_LIMIT: return "response_limit";
    case KV_E_TTS_NO_AUDIO: return "no_audio";
    case KV_E_TTS_FORMAT: return "audio_format";
    default: return "server";
    }
}
bool kv_tts_pcm_media(const char *ct)
{
    /* 兼容缺响应头和通用二进制类型；明确的文本/结构化失败页不送扬声器。 */
    if (!ct || !*ct) return true;
    while (*ct == ' ' || *ct == '\t') ct++;
    const char *end = ct + strcspn(ct, "; \t\r\n");
    static const char *const bad[] = {"text/", "application/json", "application/xml", "application/xhtml+xml",
        "audio/wav", "audio/wave", "audio/x-wav", "audio/mpeg", "audio/mp3", "audio/opus", "audio/ogg",
        "audio/flac", "audio/aac", "audio/mp4", "application/ogg", "image/", "video/", NULL};
    for (int i = 0; bad[i]; i++) {
        size_t n = strlen(bad[i]), j = 0;
        if ((size_t)(end - ct) < n) continue;
        while (j < n && tolower((unsigned char)ct[j]) == bad[i][j]) j++;
        if (j == n && (bad[i][n - 1] == '/' || ct + n == end)) return false;
    }
    return !((end - ct >= 5 && !strncasecmp(end - 5, "+json", 5)) ||
             (end - ct >= 4 && !strncasecmp(end - 4, "+xml", 4)));
}

/* ---------------- 状态机 ---------------- */
kv_state_t kv_sm_next(kv_state_t s, kv_sm_ev_t e)
{
    switch (e) {
    case KVE_STOP: case KVE_INTERRUPT: return KV_ST_IDLE;
    case KVE_ERROR: return KV_ST_ERROR;
    case KVE_START: return (s == KV_ST_IDLE || s == KV_ST_ERROR) ? KV_ST_CONNECTING : s;
    case KVE_CONNECTED: return s == KV_ST_CONNECTING ? KV_ST_LISTENING : s;
    case KVE_RELISTEN: return (s == KV_ST_SPEAKING || s == KV_ST_THINKING) ? KV_ST_LISTENING : s;
    case KVE_SPEECH_END: return s == KV_ST_LISTENING ? KV_ST_THINKING : s;
    case KVE_FIRST_TOKEN: return s;          /* 文字先到：仍算思考，直到第一段音频 */
    case KVE_FIRST_AUDIO: return (s == KV_ST_THINKING || s == KV_ST_LISTENING) ? KV_ST_SPEAKING : s;
    case KVE_PLAY_DONE: return (s == KV_ST_SPEAKING || s == KV_ST_THINKING) ? KV_ST_IDLE : s;
    }
    return s;
}
