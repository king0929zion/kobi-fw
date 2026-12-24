/* Kobi OS 纯逻辑层（无 LVGL、无 ESP-IDF 依赖，可在主机上单元测试） */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif

/* ===================== 设置 ===================== */
typedef struct {
    bool  (*get_str)(const char *key, char *out, size_t cap);
    void  (*set_str)(const char *key, const char *val);
    int32_t (*get_i32)(const char *key, int32_t def);
    void  (*set_i32)(const char *key, int32_t v);
    void  (*erase)(const char *key);      /* r3：可为空 */
    void  (*commit)(void);                /* r3：批量提交，可为空 */
    uint32_t (*failures)(void);  /* Monotonic count of failed writes/commits. Optional on host. */
} kv_backend_t;
static inline uint32_t kv_failures(const kv_backend_t *kv) { return kv && kv->failures ? kv->failures() : 0; }

typedef struct {
    int  theme;           /* 0 浅色 1 深色 */
    int  brightness;      /* 8..100 */
    int  volume;          /* 0..100 */
    bool wifi_on, bt_on, dnd;
    char kobi_name[24];
    int  shape;           /* 0..5（Bloub 卵石 云朵 软方 胶囊 水滴） */
    int  personality;     /* 0 温柔 1 活泼 2 平静 3 调皮 */
    int  voice;           /* 0 软糯 1 清亮 2 温和 3 元气 */
    int  lang;            /* 0 简体中文 1 English 2 自动（AI 回复语言） */
    /* OpenAI 兼容 API */
    char ai_base[160];
    char ai_key[200];
    char ai_model[64];
    char stt_model[48];
    char tts_model[48];
    char tts_voice[32];
    bool ltm_on;
    /* 天气：手动城市 */
    char city[48];
    float city_lat, city_lon;
    int  idle_off_s;      /* 自动熄屏秒数 */
    /* r3 */
    int  ui_lang;         /* 界面语言 0 简体中文 1 English（与 AI 回复语言 lang 分开） */
    bool dnd_alarm;       /* 勿扰时到点提醒仍响 */
    bool keep_on_timer;   /* 计时运行时保持亮屏 */
    int  ctx_budget;      /* 上下文预算（字符），0 = 默认 6000 */
    int  max_tokens;      /* 输出上限，0 = 不限 */
    int  tz;              /* 时区偏移（分钟，东八区 480） */
    char ota_url[160];    /* OTA 元数据地址（可配置） */
    bool demo;            /* 演示数据（便签/日程/记忆样例）仅在用户打开时加载 */
    int  deco;            /* 角色装饰：0 无，1..15 见 KOBI_DECOS */
} kobi_settings_t;

void kobi_settings_defaults(kobi_settings_t *s);
void kobi_settings_load(kobi_settings_t *s, const kv_backend_t *kv);
void kobi_settings_save(const kobi_settings_t *s, const kv_backend_t *kv);
/* r3：只写与 old 不同的键并批量提交；返回写入键数。ai_key 不再写入 NVS（唯一存储 /data/ai.json） */
int  kobi_settings_save_diff(const kobi_settings_t *old_s, const kobi_settings_t *s, const kv_backend_t *kv);
/* r3：旧版 NVS 里的 ai_key 读出后由调用方迁移到 ai.json，再调用此函数擦除；返回是否擦除 */
bool kobi_settings_drop_legacy_key(const kv_backend_t *kv);
void kobi_settings_sanitize(kobi_settings_t *s);
bool kobi_settings_ai_ready(const kobi_settings_t *s);   /* Base/Key/模型都已配置 */
/* 打码显示 Key：sk-…abcd */
void kobi_mask_key(const char *key, char *out, size_t cap);

/* ===================== 天气（open-meteo） ===================== */
typedef enum { WX_SUN, WX_PART, WX_CLOUD, WX_RAIN, WX_SNOW, WX_FOG, WX_THUNDER, WX_NIGHT } wx_kind_t;
typedef struct { int hour; float temp; int code; bool is_day; int prob; } wx_hour_t;   /* prob：降水概率 %（-1 未知） */
typedef struct { int wday; float tmin, tmax; int code; } wx_day_t;
typedef struct {
    float temp; int code; bool is_day;
    float today_min, today_max;      /* 含逐小时温度（修正“现在高于最高”的矛盾） */
    wx_hour_t hours[24]; int n_hours;
    wx_day_t days[3]; int n_days;
    int cur_hour;
    bool simulated;   /* r3.2：数据源标了 "kobi_simulated"（模拟器/演示注入的模拟数据），页面必须标注「模拟数据」 */
} wx_data_t;
typedef struct { char name[48]; char admin[48]; char country[32]; float lat, lon; char cc[4]; int32_t pop; } wx_place_t;   /* r4.3.2：cc 国家代码、pop 人口（排序用） */

wx_kind_t   wx_kind(int code, bool is_day);
const char *wx_text(int code);                 /* 中文天气描述 */
const char *wx_icon_name(wx_kind_t k);         /* sun/part/cloud/rain/night/snow */
/* 解析 forecast 接口 JSON；now_hour 为当前本地小时（用于截取逐小时） */
bool wx_parse_forecast(const char *json, wx_data_t *out);
int  wx_parse_geocode(const char *json, wx_place_t *out, int max);
void wx_build_forecast_url(char *out, size_t cap, float lat, float lon);
void wx_build_geocode_url(char *out, size_t cap, const char *name);
/* r4.3.2 城市搜索（设备页与 GET /weather/search 共用）：
 *  - 去掉行政后缀再查（open-meteo 搜「上海市」得到的是美国伊利诺伊州的「上海市」，搜「上海」才对）；原词也查，合并去重；
 *  - 排序：名字完全匹配 > 中文查询时中国境内 > 人口；
 *  - 返回条数；-1 = 全部请求失败（网络 / TLS / 非 200），-2 = 查询太短（中文至少 2 个字，拼音 / 英文至少 2 个字母）。 */
typedef char *(*wx_http_get_fn)(const char *url, int *status, void *ud);
int  wx_geo_variants(const char *q, char out[][64], int max);
int  wx_city_local(const char *q, wx_place_t *out, int max);
int  wx_geo_search(const char *q, wx_http_get_fn get, void *ud, wx_place_t *out, int max);
bool wx_cache_valid(time_t fetched_at, time_t now);   /* 30 分钟缓存 */

/* ===================== AI 对话 ===================== */
#define AI_EMO_N 7
/* 构造 messages JSON（含系统提示 + 最近历史）。roles: 0=user 1=assistant */
char *ai_build_messages(const char *kobi_name, const char *const *texts, const int *roles, int n);
/* r2：带语言（0 中文 1 英文 2 自动）与长期记忆 */
char *ai_build_messages2(const char *kobi_name, int lang, const char *const *memories, int nmem, const char *const *texts, const int *roles, int n);
/* 构造 chat/completions 请求体（stream=true） */
char *ai_build_chat_body(const char *model, const char *messages_json);
/* SSE 增量解析器 */
#define SSE_EVENT_MAX (64 * 1024)
typedef struct {
    char *line; size_t len, cap, budget;
    bool done, finished, overflow, skipping, api_error;
    int n_content, n_reasoning, bad_json;
    char finish[16];
} sse_parser_t;
enum { SSE_END_OK = 0, SSE_END_CUT = 1, SSE_END_OVERFLOW = 2, SSE_END_API_ERROR = 3 };
void sse_init(sse_parser_t *p);
void sse_free(sse_parser_t *p);
int  sse_end_status(const sse_parser_t *p);
/* 输入一段网络数据，每解析出一段 content 调用 on_delta */
void sse_feed(sse_parser_t *p, const char *data, size_t len, void (*on_delta)(const char *d, void *ud), void *ud);
/* 去掉回复开头的 [emo:xxx] 标记；返回情绪 id（未找到返回 NULL，tag 不完整时 *pending=true） */
const char *ai_strip_emo(const char *raw, const char **visible, bool *pending);
/* 把 URL 末尾的 / 去掉并拼接路径 */
void ai_join_url(char *out, size_t cap, const char *base, const char *path);
/* 按句子切分：返回从 from 开始第一句结束的位置（找不到返回 -1） */
int ai_next_sentence_end(const char *text, int from);


/* ===================== AI 服务商（多个 OpenAI 兼容服务商，存 /data/ai.json） ===================== */
#define PROV_MAX 8
typedef struct { const char *id, *name, *base, *model; } ai_preset_t;
extern const ai_preset_t AI_PRESETS[];      /* r4.2：11 个（OpenAI DeepSeek 通义 Kimi 智谱 豆包 硅基流动 OpenRouter Anthropic Gemini 自定义），custom 在最后 */
extern const int AI_PRESET_N;
extern const ai_preset_t STT_PRESETS[], TTS_PRESETS[];
extern const int STT_PRESET_N, TTS_PRESET_N;
typedef struct { char id[12]; char preset[12]; char name[32]; char base[160]; char key[200]; char model[64]; bool tested; uint8_t tools, tools_fb; } ai_prov_t;   /* r4.2：tools 0 auto 1 on 2 off；tools_fb = auto 时已因模型不支持降级为文本协议 */
/* 语音服务：preset "same" = 沿用默认对话服务商的地址和 Key */
typedef struct { char preset[12]; char base[160]; char key[200]; char model[64]; bool stream; } ai_voice_cfg_t;
typedef struct {
    ai_prov_t p[PROV_MAX]; int n;
    char def_id[12];
    ai_voice_cfg_t stt, tts;
    bool had_plain_keys;                  /* r4.2：读到的 ai.json 里有明文 Key（r4.1 旧档）→ 调用方应立即重写（Key 搬进 NVS） */
} ai_cfg_t;
void ai_cfg_defaults(ai_cfg_t *c);
char *ai_cfg_to_json(const ai_cfg_t *c);              /* 调用者 free */
bool ai_cfg_from_json(ai_cfg_t *c, const char *json);  /* 失败时保持默认 */
/* 新增或更新（按 id）；id 为空时自动生成。返回下标，满了返回 -1 */
int  ai_cfg_upsert(ai_cfg_t *c, ai_prov_t *p, uint32_t seed);
bool ai_cfg_remove(ai_cfg_t *c, const char *id);       /* 删掉默认时默认改为第一个可用 */
const ai_prov_t *ai_cfg_find(const ai_cfg_t *c, const char *id);
bool ai_prov_ready(const ai_prov_t *p);                 /* 地址/Key/模型齐全且 URL 合法 */
const ai_prov_t *ai_cfg_default(const ai_cfg_t *c);     /* 默认服务商；不可用时退回第一个可用；都没有返回 NULL */
/* 旧版单一配置迁移：settings 里有 Key 且没有服务商时建一条 */
bool ai_cfg_migrate(ai_cfg_t *c, const char *base, const char *key, const char *model);
/* 语音服务最终地址/Key/模型；不可用返回 false */
bool ai_voice_resolve(const ai_cfg_t *c, const ai_voice_cfg_t *v, char *base, size_t bc, char *key, size_t kc, char *model, size_t mc);
void ai_cfg_apply_preset(ai_prov_t *p, const ai_preset_t *ps);
const char *ai_host_of(const char *url, char *out, size_t cap);   /* https://api.x.com/v1 → api.x.com */
/* 解析 /models 返回，返回模型数 */
int  ai_parse_models(const char *json, char (*out)[64], int max);

/* ===================== 聊天记录（多会话，存 /data/chats.json） ===================== */
#define CL_MAX_SESS 24
#define CL_MAX_MSG  60
#define CL_MSG_MAX  8192      /* 单条消息上限（字节），会话文件 ≤ 60×8 KiB，读取上限 1 MiB */
#define CL_SESS_READ_MAX (1024 * 1024)
typedef struct { bool ai, cut; char *text; uint32_t q; int64_t ts; } cl_msg_t;   /* r4.3：q 会话内序号（单调、不复用），ts 时间 */
typedef struct { uint32_t id; int64_t ts; char title[64]; int n; int cnt; bool loaded; cl_msg_t m[CL_MAX_MSG];
                 uint32_t next_q; int64_t created; uint32_t bytes;                         /* r4.3：已发序号、创建时间、会话文件字节数 */
                 char *sum; uint32_t sum_upto; int64_t sum_at; uint8_t sum_fail; } cl_session_t;   /* r4.3：上下文摘要（覆盖到序号 sum_upto） */
typedef struct { cl_session_t *s[CL_MAX_SESS]; int n; uint32_t next_id; } chatlog_t;   /* s[0] 为最新 */
void cl_init(chatlog_t *c);
void cl_free(chatlog_t *c);
char *cl_to_json(const chatlog_t *c);
bool cl_from_json(chatlog_t *c, const char *json);
cl_session_t *cl_new_session(chatlog_t *c, int64_t ts);   /* 超出上限时丢弃最旧的 */
void cl_add(cl_session_t *s, bool ai, const char *text, int64_t ts);  /* 标题取第一句提问前 16 字 */
bool cl_delete(chatlog_t *c, uint32_t id);
cl_session_t *cl_find(chatlog_t *c, uint32_t id);
void cl_drop_empty(chatlog_t *c);
/* r3：恢复最新 max 条（返回起始下标）；按会话存储 chats/s<id>.json + 只含标题与条数的索引 chats/index.json */
int  cl_restore_from(int n, int max);
char *cl_sess_to_json(const cl_session_t *s);
bool cl_sess_load_json(cl_session_t *s, const char *json);
char *cl_index_to_json(const chatlog_t *c);
bool cl_index_from_json(chatlog_t *c, const char *json);
extern bool cl_store_readonly;     /* 索引读取失败：禁止写回，保护原档 */
int  cl_store_load_index(chatlog_t *c, const char *dir);
bool cl_store_load_sess(cl_session_t *s, const char *dir);
int  cl_store_save_sess(const chatlog_t *c, const cl_session_t *s, const char *dir);
int  cl_store_save_index(const chatlog_t *c, const char *dir);
void cl_store_delete_sess(const char *dir, uint32_t id);
int  cl_store_migrate(const char *dir);
/* ---- r4.3：对话记录同步（分页 / 搜索 / 导出 / 轮转 / 单条删除 / 摘要） ---- */
#define CL_MAX_BYTES (1536 * 1024)      /* 全部会话文件总量上限 */
#define CL_SUM_MAX   1200               /* 摘要最多字节（≈400 字） */
int  cl_page(const cl_session_t *s, uint32_t before, int limit, int *from);   /* q < before（0 = 最新）的最新 limit 条：返回条数，*from = 起始下标 */
bool cl_delete_msg(cl_session_t *s, uint32_t q);
typedef struct { uint32_t q; bool ai; int64_t ts; char snip[200]; } cl_hit_t;
int  cl_search_sess(const cl_session_t *s, const char *q, cl_hit_t *hits, int max);   /* 不区分大小写子串；snippet ≤ 60 字 */
int  cl_rotate(chatlog_t *c, uint32_t keep_id, size_t max_bytes, uint32_t *removed, int maxr);   /* 超量时从最旧整会话删除（不含 keep_id）；返回删除数（调用者删文件） */
size_t cl_total_bytes(const chatlog_t *c);
char *cl_export_md(const cl_session_t *s, const char *kobi_name);
int  cl_covered(const cl_session_t *s);       /* 被摘要覆盖的消息条数（下标 < 返回值） */
void cl_set_summary(cl_session_t *s, const char *text, uint32_t upto, int64_t at);   /* text NULL = 清除 */

/* ===================== 拼音输入法 ===================== */
typedef struct { char text[40]; int consume; } py_cand_t;
/* 候选：整句（DP 组句）> 完整词 > 前缀词 > 前几个音节组成的词 > 首音节单字。返回候选数 */
int  py_candidates(const char *buf, py_cand_t *out, int max);
/* 切分音节，用 ' 连接显示（nihao → ni'hao） */
void py_split_display(const char *buf, char *out, size_t cap);
bool py_is_syllable(const char *s, int len);

/* ===================== 文本工具 ===================== */
/* 把 has_glyph 返回 false 的字符替换为 □（生僻字占位）；返回新字符串，调用者 free */
char *text_placeholder(const char *s, bool (*has_glyph)(uint32_t cp, void *ud), void *ud);
uint32_t utf8_next(const char **p);

#ifdef __cplusplus
}
#endif
