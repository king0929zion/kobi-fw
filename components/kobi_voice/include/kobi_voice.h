/* Kobi OS r4 语音对话（kobi_voice）
 *
 * 设备拿用户自己的 Key 直连大模型 API，不经过任何中转服务端：
 *   基础模式（三段式）：DashScope Paraformer 实时识别（WebSocket）→ OpenAI 兼容 chat/completions 流式（DeepSeek / Qwen，
 *                       带 tools 函数调用）→ DashScope CosyVoice 流式合成（WebSocket），边收边播。
 *   实时模式：DashScope Qwen-Omni-Realtime（WebSocket，端到端，Manual 轮次 + function calling）。
 * 唤醒：ESP-SR WakeNet9s「你好小智」（ESP32-C5 只有无 AFE 版：半双工，Kobi 说话时不能语音打断，只能点屏/按键打断）。
 *
 * 音频链路与对话状态机（idle / listening / thinking / speaking）的思路参考小智 AI（78/xiaozhi-esp32，MIT License，
 * Copyright (c) 2025 Shenzhen Xinzhi Future Technology Co., Ltd. and Project Contributors），见 components/kobi_voice/NOTICE.md。
 * 本组件代码为 Kobi OS 重新实现的 C 版本，未复制小智源码。
 *
 * 线程约定：kv_* 控制函数可在任意线程调用；事件回调 on_event 在语音工作线程里调用，UI 侧自行转投 LVGL 线程。
 * 凭据约定：Key 只在内存中拼进 Authorization 头，任何日志/事件/错误文本都不包含 Key。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

#define KOBI_VOICE_VERSION "r4"

typedef enum { KV_MODE_PIPE = 0, KV_MODE_REALTIME = 1 } kv_mode_t;
typedef enum { KV_ST_IDLE = 0, KV_ST_CONNECTING, KV_ST_LISTENING, KV_ST_THINKING, KV_ST_SPEAKING, KV_ST_ERROR } kv_state_t;

/* 错误分类：UI 只显示「未配置」或「错误」（加一句可读原因），不伪造回复 */
typedef enum {
    KV_OK = 0,
    KV_E_NOCFG,        /* 未配置：缺 Key / 模型 */
    KV_E_AUTH,         /* 401/403：Key 无效 */
    KV_E_NET,          /* 连接失败 / 断开 */
    KV_E_TIMEOUT,      /* 超时 */
    KV_E_SERVER,       /* 服务端返回 task-failed / error 事件 / HTTP 4xx-5xx */
    KV_E_AUDIO,        /* 麦克风/扬声器不可用 */
    KV_E_NOSPEECH,     /* 没听清（不算错误，提示后回到空闲） */
    KV_E_MEM,
    KV_E_TTS_REQUEST,  /* HTTP 400 / 422 */
    KV_E_TTS_QUOTA,    /* HTTP 402 */
    KV_E_TTS_ROUTE,    /* HTTP 404 / 405 */
    KV_E_TTS_RATE,     /* HTTP 429 */
    KV_E_TTS_BUSY,     /* HTTP 503 */
    KV_E_TTS_TIMEOUT,  /* HTTP 408 / 504 or synthesis timeout */
    KV_E_TTS_NO_AUDIO,
    KV_E_TTS_CUT,
    KV_E_TTS_REJECTED,
    KV_E_TTS_FORMAT,
    KV_E_TTS_AUTH,     /* HTTP 401 / 403 */
    KV_E_TTS_NET,
    KV_E_TTS_LOCAL_BUSY,
    KV_E_TTS_FRAME,
    KV_E_TTS_ALIGNMENT,
    KV_E_TTS_LIMIT,
} kv_err_t;

typedef struct {
    int  mode;                 /* kv_mode_t */
    char stt_model[40];        /* paraformer-realtime-v2 */
    char tts_model[40];        /* cosyvoice-v3-flash */
    char tts_voice[40];        /* longxiaochun_v3 */
    char rt_model[48];         /* qwen3.5-omni-flash-realtime */
    char rt_voice[24];         /* Tina */
    char ds_host[96];          /* DashScope WebSocket 主机：dashscope.aliyuncs.com（默认）或 {WorkspaceId}.cn-beijing.maas.aliyuncs.com */
    bool wake;                 /* 唤醒词开关，默认关 */
    bool continuous;           /* 回答完自动再听一轮（没说话 6 秒后回到空闲），默认开 */
    int  tts_speed;            /* r4.0 voice.ttsSpeed：0..100，50 = 1 倍（倍率 2^((speed−50)/50)，0.5–2 倍） */
} kv_settings_t;

void kv_settings_defaults(kv_settings_t *s);
/* 语速设置 0..100 → 合成倍率（CosyVoice parameters.rate / OpenAI speed，0.5..2，保留两位小数）：2^((speed−50)/50)；越界按 50 */
float kv_tts_rate(int speed);
void kv_settings_sanitize(kv_settings_t *s);

/* 一次会话需要的全部参数（由 UI 从现有 AI 服务配置与凭据存储组装；Key 只在内存里） */
typedef struct {
    kv_settings_t set;
    char ds_key[200];          /* 百炼 DashScope Key（STT/TTS/实时都用它；DeepSeek 无语音接口） */
    char chat_base[160];       /* 三段式对话：默认服务商 OpenAI 兼容地址 */
    char chat_key[200];
    char chat_model[64];
    int  max_tokens;
    char lang_hint[8];         /* zh / en / ""（自动） */
    char instructions[1024];   /* 实时模式的系统提示（含名字、性格、情绪标记要求） */
    /* r4.2 供应商层（kprov）：三段式的对话 / 识别 / 合成各自独立选择 */
    char chat_preset[12];      /* LLM 预设 id（anthropic / gemini 走原生接口；空 = 按 chat_base 判断） */
    int  asr_api, tts_api;     /* KV_SP_DASHSCOPE（原 WebSocket 流式）/ KV_SP_OPENAI（HTTP）/ KV_SP_VOLC（HTTP） */
    char asr_base[160], asr_model[64], asr_app[36], asr_key[200];
    char tts_base[160], tts_model[64], tts_voice[64], tts_app[36], tts_key[200];
} kv_config_t;
enum { KV_SP_DASHSCOPE = 0, KV_SP_OPENAI = 1, KV_SP_VOLC = 2, KV_SP_DEEPSEEK = 3 };

/* 配置检查：返回 KV_OK 或 KV_E_NOCFG（*what 指出缺什么，便于 UI 显示「未配置」） */
kv_err_t kv_config_check(const kv_config_t *c, const char **what);

/* ---------- 事件 ---------- */
typedef enum {
    KV_EV_STATE = 1,      /* state */
    KV_EV_USER_PARTIAL,   /* text：识别中间结果（整句覆盖） */
    KV_EV_USER_FINAL,     /* text：本轮用户说的话（最终） */
    KV_EV_AI_DELTA,       /* text：助手可见文字增量（已去掉 [emo:x] 标记） */
    KV_EV_AI_DONE,        /* text：本轮助手完整可见文字；err=KV_OK 或中断/错误 */
    KV_EV_EMOTION,        /* text：情绪 id（happy/curious/...），用于 Kobi 表情 */
    KV_EV_TOOL,           /* text：工具名；detail：执行结果（给 UI 提示用，可不显示） */
    KV_EV_ERROR,          /* err + text：简短原因（不含 Key） */
    KV_EV_WAKE,           /* 唤醒词命中 */
    KV_EV_LEVEL,          /* level：麦克风电平 0..1（约 10 Hz，用于波形） */
    KV_EV_READ_DONE,
    KV_EV_TEST,           /* 测试按钮结果：err + text */
} kv_ev_type_t;

typedef struct {
    kv_ev_type_t type;
    kv_state_t state;
    kv_err_t err;
    const char *text;
    const char *detail;
    float level;
    uint32_t turn;        /* 会话轮次序号（UI 丢弃过期事件） */
} kv_event_t;

typedef void (*kv_event_cb_t)(const kv_event_t *e, void *ud);

/* 工具执行（函数调用）：name + JSON 参数 → 写入结果 JSON 文本（≤ cap）。在 UI 线程里执行（由宿主同步转投）。返回是否成功 */
typedef bool (*kv_tool_exec_t)(const char *name, const char *args_json, char *result, size_t cap, void *ud);
/* 三段式对话：用户这句话 → 完整 messages JSON（含系统提示与历史）。调用者 free */
typedef char *(*kv_build_msgs_t)(const char *user_text, void *ud);

/* r4.2：下发给模型的工具（OpenAI tools 数组 JSON，调用者 free）；为空则用组件内置的 6 个旧工具 */
typedef char *(*kv_tools_json_t)(void *ud);
typedef struct {
    kv_event_cb_t on_event;
    kv_tool_exec_t tool_exec;
    kv_build_msgs_t build_msgs;
    void *ud;
    kv_tools_json_t tools_json;
} kv_host_t;

/* ---------- 控制（任意线程） ---------- */
bool kv_init(const kv_host_t *host);
/* 开始一次对话：push_to_talk=true 时由 kv_ptt_release() 结束本句（按住说话），否则本地 VAD 判断说完 */
kv_err_t kv_start(const kv_config_t *cfg, bool push_to_talk);
void kv_ptt_release(void);     /* 按住说话松开：本句结束，开始思考 */
void kv_interrupt(void);       /* 点屏/按键打断：停止播放与生成，回到空闲（C5 无 AEC，不能语音打断） */
void kv_stop(void);            /* 结束会话（离开页面等） */
kv_state_t kv_state(void);
bool kv_busy(void);
kv_err_t kv_say(const kv_config_t *cfg, const char *text);
/* 测试按钮：三段式 = 合成一句短语音并播放；实时 = 建会话并等 session.updated。结果走 KV_EV_TEST */
kv_err_t kv_test(const kv_config_t *cfg);

/* 唤醒词：enable=true 且空闲时后台监听（与对话、录音互斥，音频忙时暂停） */
bool kv_wake_available(void);  /* 固件里带了 WakeNet 模型且初始化成功 */
void kv_wake_enable(bool on);
const char *kv_wake_word(void);   /* 「你好小智」 */

/* 错误文案（不含 Key）：kv_err_text = 未配置 / 错误 / 没听清；kv_err_reason = 一句原因 */
const char *kv_err_text(kv_err_t e);
const char *kv_err_reason(kv_err_t e);
/* 合成链路和 App 诊断共用固定文案；不回显供应商响应体。 */
kv_err_t kv_tts_http_error(int status);
const char *kv_tts_error_code(kv_err_t e);
bool kv_tts_pcm_media(const char *content_type);

/* ---------- 9 语种文案（语音相关界面） ---------- */
typedef enum {
    KS_TITLE, KS_MODE, KS_MODE_PIPE, KS_MODE_RT, KS_STT, KS_TTS, KS_VOICE, KS_CHAT, KS_RT_MODEL, KS_RT_VOICE,
    KS_WAKE, KS_WAKE_HINT, KS_TEST, KS_TESTING, KS_TEST_OK, KS_NOCFG, KS_ERROR, KS_KEY, KS_KEY_SET, KS_HOST,
    KS_LISTENING, KS_THINKING, KS_SPEAKING, KS_TAP_TALK, KS_TAP_STOP, KS_NOSPEECH, KS_HALF_DUPLEX, KS_CONTINUOUS,
    KS_FOLLOW_DEFAULT, KS_WAKE_NA, KS__N
} kv_str_id_t;
#define KV_LANG_N 9
extern const char *const KV_LANG_NAMES[KV_LANG_N];   /* 简体中文 繁體中文 English 日本語 한국어 Español Français Deutsch Русский */
const char *kv_str(kv_str_id_t id, int lang);         /* lang 越界回退简体中文 */

/* 可选项（设置页） */
typedef struct { const char *id, *name; } kv_opt_t;
extern const kv_opt_t KV_TTS_VOICES[];  extern const int KV_TTS_VOICE_N;    /* cosyvoice-v3-flash 系统音色 */
extern const kv_opt_t KV_RT_MODELS[];   extern const int KV_RT_MODEL_N;
extern const kv_opt_t KV_RT_VOICES[];   extern const int KV_RT_VOICE_N;
extern const kv_opt_t KV_STT_MODELS[];  extern const int KV_STT_MODEL_N;
extern const kv_opt_t KV_TTS_MODELS[];  extern const int KV_TTS_MODEL_N;

#ifdef __cplusplus
}
#endif
