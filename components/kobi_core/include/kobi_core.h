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
} kv_backend_t;

typedef struct {
    int  theme;           /* 0 浅色 1 深色 */
    int  brightness;      /* 8..100 */
    int  volume;          /* 0..100 */
    bool wifi_on, bt_on, dnd;
    char kobi_name[24];
    int  shape;           /* 0..5（Bloub 卵石 云朵 软方 胶囊 水滴） */
    int  personality;     /* 0 温柔 1 活泼 2 平静 3 调皮 */
    int  voice;           /* 0 软糯 1 清亮 2 温和 3 元气 */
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
} kobi_settings_t;

void kobi_settings_defaults(kobi_settings_t *s);
void kobi_settings_load(kobi_settings_t *s, const kv_backend_t *kv);
void kobi_settings_save(const kobi_settings_t *s, const kv_backend_t *kv);
void kobi_settings_sanitize(kobi_settings_t *s);
bool kobi_settings_ai_ready(const kobi_settings_t *s);   /* Base/Key/模型都已配置 */
/* 打码显示 Key：sk-…abcd */
void kobi_mask_key(const char *key, char *out, size_t cap);

/* ===================== 天气（open-meteo） ===================== */
typedef enum { WX_SUN, WX_PART, WX_CLOUD, WX_RAIN, WX_SNOW, WX_FOG, WX_THUNDER, WX_NIGHT } wx_kind_t;
typedef struct { int hour; float temp; int code; bool is_day; } wx_hour_t;
typedef struct { int wday; float tmin, tmax; int code; } wx_day_t;
typedef struct {
    float temp; int code; bool is_day;
    float today_min, today_max;      /* 含逐小时温度（修正“现在高于最高”的矛盾） */
    wx_hour_t hours[24]; int n_hours;
    wx_day_t days[3]; int n_days;
    int cur_hour;
} wx_data_t;
typedef struct { char name[48]; char admin[48]; char country[32]; float lat, lon; } wx_place_t;

wx_kind_t   wx_kind(int code, bool is_day);
const char *wx_text(int code);                 /* 中文天气描述 */
const char *wx_icon_name(wx_kind_t k);         /* sun/part/cloud/rain/night/snow */
/* 解析 forecast 接口 JSON；now_hour 为当前本地小时（用于截取逐小时） */
bool wx_parse_forecast(const char *json, wx_data_t *out);
int  wx_parse_geocode(const char *json, wx_place_t *out, int max);
void wx_build_forecast_url(char *out, size_t cap, float lat, float lon);
void wx_build_geocode_url(char *out, size_t cap, const char *name);
bool wx_cache_valid(time_t fetched_at, time_t now);   /* 30 分钟缓存 */

/* ===================== AI 对话 ===================== */
#define AI_EMO_N 7
/* 构造 messages JSON（含系统提示 + 最近历史）。roles: 0=user 1=assistant */
char *ai_build_messages(const char *kobi_name, const char *const *texts, const int *roles, int n);
/* 构造 chat/completions 请求体（stream=true） */
char *ai_build_chat_body(const char *model, const char *messages_json);
/* SSE 增量解析器 */
typedef struct { char line[2048]; size_t len; bool done; } sse_parser_t;
void sse_init(sse_parser_t *p);
/* 输入一段网络数据，每解析出一段 content 调用 on_delta */
void sse_feed(sse_parser_t *p, const char *data, size_t len, void (*on_delta)(const char *d, void *ud), void *ud);
/* 去掉回复开头的 [emo:xxx] 标记；返回情绪 id（未找到返回 NULL，tag 不完整时 *pending=true） */
const char *ai_strip_emo(const char *raw, const char **visible, bool *pending);
/* 把 URL 末尾的 / 去掉并拼接路径 */
void ai_join_url(char *out, size_t cap, const char *base, const char *path);
/* 按句子切分：返回从 from 开始第一句结束的位置（找不到返回 -1） */
int ai_next_sentence_end(const char *text, int from);

#ifdef __cplusplus
}
#endif
