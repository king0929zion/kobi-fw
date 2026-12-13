/* kobi_voice 纯逻辑层（无 ESP-IDF 依赖）：主机测试直接编译这些文件。
 * 端口层（真机 port/kv_port_esp.c、主机 tests/kv_port_posix.c）只提供 kv_os_t。 */
#pragma once
#include "kobi_voice.h"
#ifdef __cplusplus
extern "C" {
#endif

/* ================= 平台抽象 ================= */
enum { KV_CONN_ERROR = -1, KV_CONN_EOF = -2 };
typedef struct kv_conn kv_conn_t;          /* 端口层定义的 TCP / TLS 连接 */
typedef struct {
    /* 网络：tls=false 用于本地 mock（ws:// http://） */
    kv_conn_t *(*conn_open)(const char *host, int port, bool tls, int timeout_ms);
    int  (*conn_send)(kv_conn_t *c, const void *buf, size_t len);          /* 全部写完返回 len，失败 <0 */
    int  (*conn_recv)(kv_conn_t *c, void *buf, size_t cap, int timeout_ms);/* >0 字节数；0 暂无数据；KV_CONN_EOF 正常关闭；KV_CONN_ERROR 故障 */
    void (*conn_close)(kv_conn_t *c);
    bool (*conn_audio_mode)(kv_conn_t *c); /* 可空；合成独立连接开启有界非阻塞读写 */
    /* 音频：24 kHz 单声道 16 bit */
    bool (*audio_acquire)(int timeout_ms);  /* 独占音频（与提示音、录音互斥） */
    void (*audio_release)(void);
    int  (*mic_read)(int16_t *buf, int samples, int timeout_ms);           /* 读满 samples 返回 samples，失败 <0 */
    int  (*spk_write)(const int16_t *buf, int samples);                    /* 阻塞写 */
    void (*spk_power)(bool on);
    /* 系统 */
    uint32_t (*now_ms)(void);
    void (*sleep_ms)(int ms);
    uint32_t (*rand32)(void);
    bool (*thread)(void (*fn)(void *), void *arg, int stack, int prio, const char *name);
    void *(*mutex_new)(void);
    void (*lock)(void *m);
    void (*unlock)(void *m);
    void *(*big_alloc)(size_t n);           /* 大块（PSRAM） */
    /* 唤醒词（可空）：wn_feed 输入 16 kHz 样本，命中返回 true */
    int  (*wn_chunk)(void);                 /* 每次 feed 的样本数，0 = 不可用 */
    bool (*wn_feed)(const int16_t *pcm16k);
    void (*log)(const char *msg);           /* 可空；不会传入 Key */
} kv_os_t;

void kv_set_os(const kv_os_t *os);
const kv_os_t *kv_os(void);

/* ================= 工具函数 ================= */
size_t kv_b64_enc_len(size_t n);
size_t kv_b64_encode(const uint8_t *in, size_t n, char *out);             /* 写入 out（含 '\0'），返回长度 */
long   kv_b64_decode(const char *in, size_t n, uint8_t *out, size_t cap);  /* 返回字节数，非法 <0 */
void   kv_sha1(const uint8_t *data, size_t len, uint8_t out[20]);
typedef struct { bool tls; char host[128]; int port; char path[256]; } kv_url_t;
bool   kv_url_parse(const char *url, kv_url_t *u);                         /* ws/wss/http/https */
void   kv_uuid(char out[37], uint32_t (*rnd)(void));                       /* 8-4-4-4-12 小写 */
void   kv_task_id(char out[33], uint32_t (*rnd)(void));                    /* 32 位十六进制（DashScope task_id 用 UUID 去横线也接受；这里用带横线 UUID） */
/* 24 kHz → 16 kHz（3:2，带简单低通），返回输出样本数；state 保存跨块余量 */
typedef struct { int16_t hist[2]; int16_t keep; int phase; } kv_rs_t;
int    kv_resample_24_16(kv_rs_t *st, const int16_t *in, int n, int16_t *out);

/* 能量 VAD：说话开始后静音 silence_ms 判定说完；一直没说话 nospeech_ms 超时；单句最长 max_ms */
typedef struct {
    int silence_ms, nospeech_ms, max_ms;
    float thr_on, thr_off;     /* RMS 阈值（0..32767） */
    float noise;               /* 自适应噪声底 */
    int t_ms, voiced_ms, quiet_ms;
    bool speaking, ended, timeout, nospeech;
} kv_vad_t;
void  kv_vad_init(kv_vad_t *v, int silence_ms, int nospeech_ms, int max_ms);
float kv_rms(const int16_t *pcm, int n);
/* 输入一块（任意长度，按 24 kHz 计时），返回 true 表示本句结束（ended / timeout / nospeech 之一置位） */
bool  kv_vad_feed(kv_vad_t *v, const int16_t *pcm, int n, int rate);

/* 播放环形缓冲：预缓冲 prebuf 样本后才开始播放；写满时 write 返回实际写入数；flush 立即清空（打断） */
typedef struct {
    int16_t *buf; int cap, head, tail, count;
    int prebuf; bool started, eos;
    uint32_t underruns, overflows, total_in, total_out;
} kv_ring_t;
void kv_ring_init(kv_ring_t *r, int16_t *mem, int cap, int prebuf);
int  kv_ring_write(kv_ring_t *r, const int16_t *pcm, int n);
/* 取出最多 n 个样本；没到预缓冲且未 eos 返回 0；到达 eos 后取完返回 0。欠载（已开始但缓冲空、未 eos）计一次 underrun */
int  kv_ring_read(kv_ring_t *r, int16_t *out, int n);
void kv_ring_flush(kv_ring_t *r);
void kv_ring_eos(kv_ring_t *r);
bool kv_ring_drained(const kv_ring_t *r);

/* 句子切分（流式合成按句送 TTS）：返回 text[from..] 中第一句结束后的下标，没有返回 -1。force=true 时把剩余全部当一句 */
int  kv_sentence_cut(const char *text, int from, bool force);
/* 去掉 [emo:xxx] 前缀：返回情绪 id（写入 emo），*visible 指向可见文字；标记不完整时 *pending=true */
bool kv_strip_emo(const char *raw, char *emo, size_t cap, const char **visible, bool *pending);

/* ================= WebSocket 客户端（RFC 6455，客户端掩码） ================= */
typedef struct {
    kv_conn_t *c;
    uint8_t *rx; size_t rx_len, rx_cap;     /* 原始接收缓冲 */
    uint8_t *msg; size_t msg_len, msg_cap;  /* 正在拼接的消息（分片） */
    int msg_op;                              /* 1 文本 2 二进制 */
    bool closed;
    int http_status;
    int close_code;
} kv_ws_t;
enum { KV_WS_TEXT = 1, KV_WS_BIN = 2, KV_WS_CLOSE = 8, KV_WS_PING = 9, KV_WS_PONG = 10 };
/* 握手：额外请求头（每行 "Name: value\r\n"）由 headers 给出。返回 0 成功；<0 失败，http_status 为服务器状态码（401 等） */
int  kv_ws_connect(kv_ws_t *ws, const char *url, const char *headers, int timeout_ms);
int  kv_ws_send(kv_ws_t *ws, int op, const void *data, size_t len);
int  kv_ws_send_text(kv_ws_t *ws, const char *s);
/* 收一条完整消息：返回 op（1/2/8），0 超时，<0 断开。数据在 ws->msg（文本以 '\0' 结尾），长度 ws->msg_len。自动回 pong */
int  kv_ws_recv(kv_ws_t *ws, int timeout_ms);
void kv_ws_close(kv_ws_t *ws);

/* ================= HTTP POST 流式 ================= */
/* on_data 每收到一段 body 调用；返回 HTTP 状态码，<0 网络失败（-2 超时）。abort 非空且置位时提前结束（返回 -3） */
int kv_http_post_stream(const char *url, const char *headers, const char *body, int timeout_ms,
                        void (*on_data)(const char *d, size_t n, void *ud), void *ud, volatile bool *abort);
/* r4.2：二进制 body；headers 里带 Content-Type 时不加默认的 JSON / SSE 头；want_hdr 非空时把该响应头的值写进 hdr_out；
 * want_hdr = ":status" 时在第一次 on_data 之前写入状态码（边收边播用来先判断是不是 200） */
int kv_http_post_ex(const char *url, const char *headers, const void *body, size_t body_len, int timeout_ms,
                    void (*on_data)(const char *d, size_t n, void *ud), void *ud, volatile bool *abort,
                    const char *want_hdr, char *hdr_out, size_t hcap);

/* 原始合成/诊断：响应元数据在第一次数据回调前填好，非 200 不读响应体；
 * 不完整响应返回 KV_HTTP_INCOMPLETE，非法边界返回 KV_HTTP_BAD_FRAME。 */
typedef struct { int status; char content_type[96]; } kv_http_audio_t;
enum { KV_HTTP_INCOMPLETE = -4, KV_HTTP_BAD_FRAME = -5, KV_HTTP_LIMIT = -6 };
int kv_http_post_audio(const char *url, const char *headers, const void *body, size_t body_len, int timeout_ms,
                       void (*on_data)(const char *d, size_t n, void *ud), void *ud, volatile bool *abort,
                       kv_http_audio_t *info);
/* PCM 连通性探测不缓存、不播放：完整消费整个音频响应，仅计合成字节数。 */
int kv_http_probe_pcm(const char *url, const char *headers, const void *body, size_t body_len, int timeout_ms,
                      int total_ms, kv_http_audio_t *info, size_t *received);

/* ================= 协议：DashScope 与 OpenAI 兼容 ================= */
/* Paraformer 实时识别 */
char *kv_asr_run_task(const char *task_id, const char *model, int sample_rate, const char *lang_hint);
char *kv_dash_finish_task(const char *task_id, bool cancel);   /* cancel 只对 CosyVoice 有意义 */
/* CosyVoice 流式合成 */
char *kv_tts_run_task(const char *task_id, const char *model, const char *voice, int sample_rate, int volume, float rate);
char *kv_tts_continue(const char *task_id, const char *text);
/* DashScope 服务端事件（Paraformer / CosyVoice 共用 header.event） */
typedef enum { KD_UNKNOWN = 0, KD_STARTED, KD_RESULT, KD_FINISHED, KD_FAILED } kd_ev_t;
typedef struct {
    kd_ev_t ev;
    char task_id[48];
    char text[512];          /* ASR：sentence.text */
    bool sentence_end, heartbeat;
    char out_type[24];       /* TTS：sentence-begin / sentence-synthesis / sentence-end */
    char err_code[48], err_msg[160];
} kd_event_t;
bool kv_dash_parse(const char *json, kd_event_t *e);

/* Qwen-Omni-Realtime */
char *kv_rt_session_update(const kv_config_t *c, const char *tools_json);
char *kv_rt_append(const int16_t *pcm, int n);       /* input_audio_buffer.append（Base64） */
char *kv_rt_simple(const char *type);                /* input_audio_buffer.commit / response.create / response.cancel / input_audio_buffer.clear */
char *kv_rt_tool_output(const char *call_id, const char *output);
typedef enum {
    KR_UNKNOWN = 0, KR_SESSION_CREATED, KR_SESSION_UPDATED, KR_ERROR, KR_SPEECH_STARTED, KR_SPEECH_STOPPED, KR_COMMITTED,
    KR_USER_TRANSCRIPT, KR_RESP_CREATED, KR_AUDIO_DELTA, KR_AUDIO_DONE, KR_TRANSCRIPT_DELTA, KR_TRANSCRIPT_DONE,
    KR_TEXT_DELTA, KR_TEXT_DONE, KR_FUNC_DONE, KR_RESP_DONE, KR_OTHER
} kr_ev_t;
typedef struct {
    kr_ev_t ev;
    char *text;              /* 增量文字 / 转录 / 错误信息（malloc，kv_rt_event_free 释放） */
    uint8_t *audio; size_t audio_len;   /* 解码后的 PCM 字节 */
    char call_id[64], name[48];
    char *args;
    char status[24];         /* response.done 的 status */
    char err_code[48];
} kr_event_t;
bool kv_rt_parse(const char *json, kr_event_t *e);
void kv_rt_event_free(kr_event_t *e);

/* OpenAI 兼容 chat/completions：在 messages 外包上 model/stream/tools 等；vendor 额外字段（关闭思考） */
char *kv_chat_body(const char *model, const char *messages_json, const char *tools_json, int max_tokens, const char *base_url);
/* 流式 SSE 累加器：content 增量与 tool_calls 片段拼接 */
#define KV_TC_MAX 4
typedef struct { char id[64]; char name[48]; char *args; size_t args_len; } kv_toolcall_t;
typedef struct {
    char *line; size_t line_len, line_cap;
    bool done;                 /* 收到 [DONE] */
    char finish[24];
    kv_toolcall_t tc[KV_TC_MAX]; int n_tc;
    bool api_error; char err_msg[160];
    int n_events;
} kv_sse_t;
void kv_sse_init(kv_sse_t *s);
void kv_sse_free(kv_sse_t *s);
void kv_sse_feed(kv_sse_t *s, const char *d, size_t n, void (*on_content)(const char *delta, void *ud), void *ud);
/* 把助手 tool_calls 与工具结果追加进 messages（JSON 数组文本），返回新 messages（调用者 free） */
char *kv_msgs_append_tools(const char *messages_json, const kv_sse_t *s, const char *const *results);
char *kv_msgs_append_assistant(const char *messages_json, const char *text);

/* ================= Kobi 工具（函数调用） ================= */
const char *kv_tools_openai(void);      /* chat/completions 的 tools 数组 JSON */
const char *kv_tools_realtime(void);    /* Omni session.update 的 tools 数组（文档格式与 OpenAI 相同：type=function + function{}） */
bool kv_tool_known(const char *name);

/* ================= 错误文本 ================= */
const char *kv_err_text(kv_err_t e);    /* 未配置 / 错误 / 没听清 */
const char *kv_err_reason(kv_err_t e);  /* 一句原因：Key 无效 / 网络不通 / 超时 / 服务端错误… */

/* ================= 状态机（纯逻辑，主机测试） ================= */
typedef enum { KVE_START, KVE_CONNECTED, KVE_SPEECH_END, KVE_FIRST_TOKEN, KVE_FIRST_AUDIO, KVE_PLAY_DONE, KVE_INTERRUPT, KVE_ERROR, KVE_STOP, KVE_RELISTEN } kv_sm_ev_t;
kv_state_t kv_sm_next(kv_state_t s, kv_sm_ev_t e);

#ifdef __cplusplus
}
#endif
