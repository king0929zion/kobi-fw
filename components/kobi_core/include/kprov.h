/* Kobi OS r4.2：AI / 语音供应商抽象层（纯逻辑，主机可测）。设计见 docs/DESIGN-r4.2.md §4。
 *  - LLM 适配器：openai（兼容：DeepSeek、通义、Kimi、智谱、豆包方舟、硅基流动、OpenRouter、OpenAI、自定义）/ anthropic / gemini
 *    —— 统一请求描述 kp_req_t（URL + 头 + 体）+ 统一流解析 kp_stream_t（正文、推理、工具调用、结束、错误）。
 *  - ASR / TTS 适配器：dashscope（WebSocket 流式，仍在 kobi_voice）/ openai 兼容（HTTP）/ volc 火山引擎（HTTP）。
 *  - 错误统一用 ai_err_t（kobi_r3.h），重试策略、Key 存储（只存 NVS）、掩码、旧设置迁移。
 * 两个 HTTP 栈（文字聊天 esp_http_client、语音模块自带 TLS 客户端）都只负责「发 kp_req_t + 把字节喂给 kp_stream」。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "kobi_core.h"
#include "kobi_r3.h"
#include "cJSON.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef enum { KP_LLM = 0, KP_ASR = 1, KP_TTS = 2 } kp_kind_t;
typedef enum { KPA_OPENAI = 0, KPA_ANTHROPIC = 1, KPA_GEMINI = 2, KPA_DASHSCOPE = 3, KPA_VOLC = 4, KPA_DEEPSEEK = 5 } kp_api_t;

/* ---------- 预设 ---------- */
int  kp_llm_api(const char *preset, const char *base);    /* 预设 → KPA_*（custom 按 baseUrl 猜：anthropic.com → A，googleapis → G，其余 O） */
bool kp_llm_needs_tool_reasoning(const char *base); /* official DeepSeek only */
const char *kp_api_name(int api);                         /* openai / anthropic / gemini / dashscope / volc */
/* 语音预设 */
typedef struct { const char *id, *name; uint8_t api; const char *base, *model, *voice; bool need_app_id, streaming; } kp_speech_preset_t;
enum { KP_DEEPSEEK = 3, KP_SPEECH_COUNT = 4 };
extern const kp_speech_preset_t KP_ASR_PRESETS[], KP_TTS_PRESETS[];
extern const int KP_ASR_N, KP_TTS_N;
const kp_speech_preset_t *kp_speech_preset(int kind, const char *id);

/* ---------- Key 存储：只存 NVS（键 pk_<l|a|t>_<id>），协议只给掩码 ---------- */
void kp_keys_backend(const kv_backend_t *kv);
bool kp_key_get(int kind, const char *id, char *out, size_t cap);
bool kp_key_set(int kind, const char *id, const char *key);   /* NULL / "" = 删除；返回写入并读回一致 */
bool kp_key_has(int kind, const char *id);
void kp_key_name(int kind, const char *id, char *out, size_t cap);
void kp_mask(const char *key, char *out, size_t cap);         /* sk-…abcd；短于 10 字符只给 … */

/* ---------- 语音供应商配置（/data/speech.json，不含 Key） ---------- */
typedef struct { char base[160]; char model[64]; char voice[64]; char app_id[36]; } kp_speech_cfg_t;
typedef struct {
    char asr[12], tts[12];                       /* 当前：dashscope / openai / volc / deepseek */
    kp_speech_cfg_t a[KP_SPEECH_COUNT], t[KP_SPEECH_COUNT];                  /* 下标同 KP_ASR_PRESETS / KP_TTS_PRESETS */
    bool a_saved[KP_SPEECH_COUNT], t_saved[KP_SPEECH_COUNT];
} kp_speech_t;
void  kp_speech_defaults(kp_speech_t *s);
char *kp_speech_to_json(const kp_speech_t *s);
bool  kp_speech_from_json(kp_speech_t *s, const char *json);
int   kp_speech_index(int kind, const char *id);  /* −1 未知 */
/* 合成某个语音供应商的最终参数；dashscope 无自己的 Key 时沿用 LLM 通义的 Key（key_from 写 "llm:qwen"） */
bool  kp_speech_ready(const kp_speech_t *s, const ai_cfg_t *ai, int kind, const char *id, char *key, size_t kcap, char *key_from, size_t kfcap);

/* ---------- r4.3.2：语音就绪判定（设备语音入口、GET /ai voiceReady、GET /voice/status 共用这一处） ----------
 * mode 0 pipeline / 1 realtime；asr / tts 0 dashscope 1 openai 2 volc（= voice.asrProvider / ttsProvider，唯一真相 NVS x_asr / x_tts）。
 * 返回 NULL = 就绪；否则第一个缺的："DashScope Key" / "chat" / "stt" / "tts" / "realtime model"。 */
typedef struct { int mode; const char *stt_model, *tts_model, *tts_voice, *rt_model; int asr, tts; } kp_voice_sel_t;
const char *kp_voice_missing(const kp_voice_sel_t *v, const kp_speech_t *s, const ai_cfg_t *ai);
bool kp_ds_key(const ai_cfg_t *ai, char *out, size_t cap);   /* 百炼 Key：dashscope 自己的（ASR → TTS）优先，否则沿用 LLM 通义的 */
const char *kp_voice_missing_text(const char *missing);       /* 给人看的中文：百炼 Key / 对话模型 / 识别服务 / 合成服务 / 实时模型 */
const char *kp_speech_id(int kind, int idx);                  /* 0..3 → dashscope / openai / volc / deepseek；越界 dashscope */

/* ---------- 迁移（r4.1 → r4.2）：ai.json 里的明文 Key 搬进 NVS，并返回需要重写 ai.json ---------- */
/* ai_cfg_from_json 读到 key 时会留在内存里；本函数把每个非空 key 写进 NVS，返回搬了几个（调用方随后用不含 Key 的格式重写 ai.json） */
int  kp_migrate_keys(ai_cfg_t *c);
/* 从 NVS 把 Key 装回内存（设备内部使用；任何对外输出都不含 Key） */
void kp_load_keys(ai_cfg_t *c);

/* ---------- 请求描述 ---------- */
#define KP_HDR_MAX 768
typedef struct {
    char url[400];
    char headers[KP_HDR_MAX];    /* "Name: value\r\n" 逐行（不含 Host / Content-Length） */
    char *body;                  /* malloc */
    size_t body_len;
    int api;                     /* 流解析格式 */
    int connect_ms, first_ms, idle_ms, total_ms;
} kp_req_t;
void kp_req_free(kp_req_t *r);

/* LLM：messages_json 是 OpenAI 格式（system / user / assistant(+tool_calls) / tool），各适配器自行转换。
 * tools_json 为 OpenAI tools 数组（ktools_openai_json），NULL = 不带工具。返回 false = 配置不全 */
bool kp_llm_request(const ai_prov_t *p, const char *messages_json, const char *tools_json, int max_tokens, bool low_latency, kp_req_t *out);

/* ---------- 统一流解析 ---------- */
#define KP_TC_MAX 4
typedef struct { char id[64]; char name[48]; char *args; size_t len; } kp_tc_t;
typedef struct {
    int api;
    char *line; size_t llen, lcap;
    bool capture_tool_reasoning, reasoning_lost;
    char *tool_reasoning; size_t reasoning_len, reasoning_cap;
    char *raw; size_t rlen;          /* 非 SSE 的错误体（前 2 KB） */
    bool done, api_error, overflow;
    int n_text, n_reason, bad_json;
    char finish[24];
    char err_msg[160];
    kp_tc_t tc[KP_TC_MAX]; int n_tc;
    int cur_block;                   /* anthropic：当前 tool_use 块 */
    void (*on_text)(const char *d, void *ud);
    void (*on_reason)(void *ud);
    void *ud;
} kp_stream_t;
void kp_stream_init(kp_stream_t *s, int api, void (*on_text)(const char *, void *), void (*on_reason)(void *), void *ud);
void kp_stream_feed(kp_stream_t *s, const char *d, size_t n);
void kp_stream_end(kp_stream_t *s);       /* 刷出最后一行（Gemini 没有 [DONE]） */
void kp_stream_free(kp_stream_t *s);
/* 结束状态：AE_NONE 成功；AE_CUT 中断（没收到结束标记）；AE_SERVER 流内错误；AE_TOOLONG 单事件超长 */
ai_err_t kp_stream_status(const kp_stream_t *s);
/* 工具调用 → OpenAI 格式的 assistant 消息 + tool 消息，追加到 messages（返回新串，调用者 free） */
char *kp_msgs_add_tools(const char *messages_json, const kp_stream_t *s, const char *const *results);
char *kp_msgs_add_text(const char *messages_json, const char *role, const char *text);

/* 工具只允许前三轮执行，另留一次最终总结机会。账本只在本次问答内持有；
 * 已执行/已发起确认的调用（包括不同 call id 下重试同一 JSON 参数）不再次提交。 */
enum { KP_TOOL_ROUNDS = 3, KP_TOOL_CALLS = KP_TOOL_ROUNDS * KP_TC_MAX };
typedef struct { char *name; cJSON *args; char *result; } kp_tool_receipt_t;
typedef struct {
    kp_tool_receipt_t r[KP_TOOL_CALLS];
    struct { char *id; int receipt; } ids[KP_TOOL_CALLS];
    int n, n_ids, ok, failed, pending, uncertain;
} kp_tool_turn_t;
typedef bool (*kp_tool_exec_fn)(const char *name, const char *args, char *out, size_t cap, void *ud);
const char *kp_tool_turn_call(kp_tool_turn_t *t, const char *id, const char *name, const char *args,
                             kp_tool_exec_fn exec, void *ud, bool *attempted);
bool kp_tool_stream_safe(const kp_stream_t *s);
void kp_tool_turn_note(const kp_tool_turn_t *t, const char *why, char *out, size_t cap);
void kp_tool_turn_clear(kp_tool_turn_t *t);

/* ---------- 错误与重试 ---------- */
/* HTTP 状态 + 响应体 → 统一错误；msg（可空）写一句服务端原因（不含 Key，截 100 字节） */
ai_err_t kp_classify(int http_status, const char *body, char *msg, size_t mcap);
/* 是否重试：返回等待毫秒，−1 不重试。只有还没收到正文（started=false）时才重试，最多 1 次 */
int kp_retry_delay(ai_err_t e, int attempt, bool started);
/* 400 且错误文本提到 tools / function → 模型不支持工具（供应商 tools=auto 时自动降级） */
bool kp_tools_unsupported(int http_status, const char *body);

/* ---------- 语音 HTTP 适配器 ---------- */
/* ASR：wav 整句。openai = multipart；volc = JSON(base64)。uuid 由调用方给（36 字节） */
bool kp_asr_request(int api, const kp_speech_cfg_t *c, const char *key, const uint8_t *wav, size_t wav_len, const char *lang, const char *uuid, kp_req_t *out);
/* ASR 响应 → 文本（malloc）；状态码头（volc 的 X-Api-Status-Code）可空 */
char *kp_asr_parse(int api, int http_status, const char *status_hdr, const char *body, ai_err_t *err);
/* TTS：一句。openai 返回原始 PCM 24 kHz；volc 返回 JSON(base64 PCM 24 kHz) */
bool kp_tts_request(int api, const kp_speech_cfg_t *c, const char *key, const char *text, float speed, const char *uuid, kp_req_t *out);
/* volc：JSON → PCM（malloc，*n 字节）；openai 不需要（响应体即 PCM） */
uint8_t *kp_tts_volc_pcm(const char *body, size_t *n, ai_err_t *err);

#ifdef __cplusplus
}
#endif
