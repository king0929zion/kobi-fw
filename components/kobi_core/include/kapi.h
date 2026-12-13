/* Kobi 设备管理协议 v1（kobi-protocol/API.md）的设备端实现：纯逻辑、无 LVGL / ESP-IDF 依赖。
 * 固件（main/hal_esp_net.c 的 httpd）与模拟器（sim/sim_http.c）都把 /api/v1 下的请求转到 UI 线程调用 kapi_handle()；
 * 设备动作（亮度、Wi-Fi、OTA……）通过 kapi_host_t 回调交给宿主。主机测试：tests/test_api.c。
 * 秘密（Key、Wi-Fi 密码、令牌）不进日志、事件、错误文本和备份。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <time.h>
#include "kobi_core.h"
#include "cJSON.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KAPI_PROTO 1
#define KAPI_PROTO_MINOR 3                         /* r4.3：协议 v1.3（CHANGES-r4.3.md）；X-Kobi-Proto: 1.3 才看得到 1.3 字段 */
#define KAPI_BODY_MAX (512 * 1024)
#define KAPI_CHUNK_MAX (64 * 1024)

/* ---------- 新增设置（r4.0，NVS 键前缀 x_） ---------- */
#define KAPI_FWD_N 7
typedef struct {
    bool bt_auto;
    int  wallpaper, wall_lift, font_size;          /* wallpaper 0 solid 1 grad 2 art；font 0 s 1 m 2 l 3 xl */
    int  expression, anim_speed; bool idle_life;   /* expression 0 calm 1 happy 2 curious 3 sleepy 4 shy；anim 75/100/125 */
    int  sleep_idle_min; bool night_sleep; char night_from[6], night_to[6];
    int  face, hour12; bool show_sec, show_date, show_week, ntp, aod; int tz_idx;
    char persona[3204];
    int  v_mode; char v_stt[40], v_tts[40], v_voice[40], v_rtm[48], v_rtv[24]; int tts_speed; bool v_wake; int wake_word; bool v_cont;
    bool mem_auto; int mem_freq, dd_freq;
    bool fwd; bool fwd_apps[KAPI_FWD_N]; bool dnd_sched; char dnd_from[6], dnd_to[6];
    int  remind_lead, remind_way; bool phone_cal;
    int  wx_src, unit;
    /* ---- r4.2（协议 1.2，DESIGN-r4.2；NVS 键见 kapi_ext_load） ---- */
    bool bub_on, bub_quiet, bub_src[5]; int bub_freq;      /* bubble.*：src 顺序 sched env weather thought app */
    int  env_off10; bool env_alerts;                       /* env.offset（0.1 °C，−50..20）、env.alerts */
    bool ai_tools, perf;                                   /* ai.tools、device.perfStats */
    int  asr_prov, tts_prov;                               /* voice.asrProvider / ttsProvider：0 dashscope 1 openai 2 volc */
    /* ---- r4.3（协议 1.3，DESIGN-r4.3） ---- */
    int  dim_after_min; bool night_mode; int night_level, night_wake_s;   /* power.* */
    char call_user[40]; int speech_style; bool emoji;                      /* kobi.callUser / speechStyle / emoji */
    bool mood; int mood_level; bool bub_src_mood;                          /* kobi.mood / moodLevel、bubble.srcMood */
    bool auto_sum; int mem_topk; bool save_chats;                          /* ai.autoSummary / memoryTopK、memory.saveChats */
} kapi_ext_t;
void kapi_ext_defaults(kapi_ext_t *x);
void kapi_ext_load(kapi_ext_t *x, const kv_backend_t *kv);
void kapi_ext_save(const kapi_ext_t *x, const kv_backend_t *kv);
#define KAPI_SCHEMA 5                              /* NVS 键 x_schema：r4.0 = 4，r4.2 = 5（Key 搬进 NVS）；旧版没有这个键 */
/* 开机在 kobi_settings_load + kapi_ext_load 之后调用一次：从 r2/r3/r3.1/r3.2 升级时补齐新键并写 x_schema。
 * 返回迁移前的版本（0 = 旧版；>= KAPI_SCHEMA 表示无需迁移）。 */
int  kapi_migrate(kobi_settings_t *s, kapi_ext_t *x, const kv_backend_t *kv);
int  kapi_tz_idx_for_offset(int minutes);           /* 固定偏移（分钟）→ KAPI_TZ_* 下标，找不到 -1 */
extern const char *const KAPI_TZ_ID[]; extern const char *const KAPI_TZ_POSIX[]; extern const int KAPI_TZ_MIN[]; extern const int KAPI_TZ_N;
extern const char *const KAPI_FWD_APPS[KAPI_FWD_N];
extern const char *const KAPI_EXPR5[5];
bool kapi_hhmm(const char *s, int *minutes);      /* "HH:MM" → 分钟 */
bool kapi_in_window(const char *from, const char *to, int now_min);
/* r4.0 设置生效用的纯逻辑（宿主在 apply / 绘制时调用；tests/test_api.c 单测） */
enum { KAPI_FONT_BODY = 0, KAPI_FONT_BUBBLE = 1 };
int   kapi_font_px(int font_size, int role);      /* display.fontSize s/m/l/xl：正文（便签、AI 回复）12/13/15/16 px，用户气泡 11/12/13/15 px；m = r3 现状 */
bool  kapi_remind_face(int remind_way);           /* sched.remindWay：both / face → 日程到点 Kobi 做表情 */
bool  kapi_remind_sound(int remind_way);          /* both / sound → 日程到点响提示音（仍受勿扰策略约束） */
int   kapi_temp_round(float celsius, int unit);   /* weather.unit：0 c 摄氏四舍五入；1 f 先换华氏（×9/5+32）再四舍五入 */
float kapi_temp_conv(float celsius, int unit);    /* 不取整版本（室内传感器显示一位小数） */

/* ---------- 宿主回调（全部在 UI 线程调用；不需要的可留空） ---------- */
typedef struct {
    int64_t (*now)(void);                                  /* Unix 秒 */
    void (*localtime)(struct tm *out);
    void (*random)(uint8_t *buf, size_t n);
    const kv_backend_t *kv;
    const char *(*data_dir)(void);
    kobi_settings_t *set;                                  /* g_set */
    kapi_ext_t *ext;                                       /* g_ext */
    void (*settings_committed)(void); /* refresh device-side diff baseline after API writes */
    void (*apply)(const char *group);                      /* App 改了某组设置：立即生效（亮度、主题、时区、语音……） */
    void (*show_pair_code)(const char *code);              /* NULL = 收起 */
    void (*paired)(const char *client_name);
    void (*info)(cJSON *o);
    void (*status)(cJSON *o);
    void (*storage)(cJSON *o);
    void (*wifi_get)(cJSON *o);
    void (*wifi_set_on)(bool on);
    void (*wifi_scan_start)(void);
    void (*wifi_scan_get)(cJSON *o);
    void (*wifi_connect)(const char *ssid, const char *pass);
    bool (*wifi_forget)(const char *ssid);
    void (*bt_get)(cJSON *o);
    bool (*bt_unbond)(const char *addr);
    void (*emote)(const char *expr, int ms);
    void (*preview_deco)(int deco);
    void (*alarm_ring)(const char *id, const char *label, const char *hhmm);
    bool (*alarm_stop)(void);
    int  (*ai_test_start)(const char *target);             /* 0 已开始；409 忙 */
    void (*ai_test_get)(cJSON *o);
    bool (*notify)(const char *app, const char *title, const char *text, bool banner);
    void (*weather_get)(cJSON *o);
    void (*weather_refresh)(void);
    int  (*weather_search)(const char *q, cJSON *items);   /* 设备上在 HTTP 任务里同步完成；模拟器返回空。r4.3.2：返回 0 / -1 上游失败 / -2 太短 */
    int  (*selftest_start)(void);
    void (*selftest_get)(cJSON *o);
    void (*coredump)(cJSON *o);
    void (*reboot)(int delay_ms);
    void (*factory_reset)(void);
    /* OTA：begin 校验元数据并擦写分区，返回 NULL 或错误文本 */
    const char *(*ota_begin)(const char *board, const char *version, uint32_t size, const char *sha256_hex, const char *sig_b64);
    const char *(*ota_write)(const void *d, size_t n);
    const char *(*ota_commit)(void);                       /* 成功后宿主自行延时重启 */
    void (*ota_abort)(void);
    int  (*memory_extract)(void);                          /* 0 已开始；409 未配置/忙 */
    int  (*dream_generate)(void);                          /* 0 已开始；409 未配置；410 最近没聊天 */
    void (*changed)(const char *what);                     /* 数据被 App 改了：notes / calendar / alarms / stars / dreams / ai / * —— 页面重新加载 */
    void (*clients_changed)(int n);                        /* r4.0：已配对手机数变了（配对 / 解除 / 恢复出厂）—— mDNS TXT paired=0|1（API.md §1） */
    /* ---- r4.1 ---- */
    bool (*rng_ok)(void);                                  /* 随机源可靠（真机：射频已开启的硬件 RNG）；为空或返回 false → 拒绝配对（503 no_entropy） */
    void (*confirm_request)(const char *task_id, const char *kind, const char *text);  /* 弹机身确认框；结果用 kapi_confirm() 回报。task_id 为 NULL = 收起 */
    void (*pair_window_changed)(bool open);                /* 配对窗口开 / 关（mDNS TXT pw=0|1、设置页刷新） */
    void (*memory_status)(cJSON *o);                       /* GET /memory/extract：提炼进度（running、lastOkAt、lastError、sessions） */
    void (*ai_test_fail)(const char *target, const char *why);   /* 未配置等没能开始：把自检结果落成终态（GET /ai/test 看到同一结果） */
    /* ---- r4.2 ---- */
    int  (*provider_test)(int kind, const char *id);       /* POST /providers/test：0 已开始；409 忙。结果用 kapi_task_done("provider_test", …) */
    void (*perf_get)(cJSON *o);                            /* /info.perf（device.perfStats 打开时） */
    void (*diag_get)(cJSON *o);                            /* GET /api/v1/diag：脱敏诊断包（与设备导出到 SD 的同一份） */
    int  (*ota_pull_check)(const char *manifest_url);      /* POST /ota/check：0 已开始；409 忙。结果 kapi_task_done("ota_check", …) */
    int  (*ota_pull_install)(void);                        /* 机身确认后调用：0 已开始；412 没有检查通过的更新。进度 kapi_ota_pull_progress */
    /* ---- r4.3 ---- */
    void (*power_get)(cJSON *o);                           /* GET /power：state、backlight、nightWindow、since */
    void (*mood_get)(cJSON *o);                            /* GET /kobi/mood：enabled、state、expression、since、cause */
    chatlog_t *(*chatlog)(void);                           /* 设备上的会话列表（UI 线程独占）；为空 = 不支持 /chats */
    uint32_t (*chat_open_id)(void);                        /* 当前在 AI 页打开的会话（轮转时不删），0 = 无 */
    bool (*coredump_raw)(uint8_t **buf, size_t *n);        /* 读出整份转储（PSRAM，调用者 free）；没有 false */
    void (*coredump_erase)(void);
    int  (*secrets)(char **out, int max);                  /* 设备已知秘密明文（Key / Wi-Fi 密码 / 令牌），转储脱敏用；返回条数，调用者逐个 memset+free */
    void (*app_connected)(void);                           /* App「刚连上」：本次开机后某台手机第一次带令牌请求，或距它上次请求 ≥ KAPI_APP_RECONNECT_S（情绪 → 好奇） */
    /* r4.3.1：App 读到 wifi_connect 回执后调用，设备 3 秒后关配网热点；返回调用时热点是否开着 */
    bool (*wifi_prov_done)(void);
    /* ---- r4.3.2 ---- */
    const char *(*mic_state)(void);                        /* GET /voice/status 的 mic："ok" / "busy" / "codec_fail" / "unknown" */
    bool (*time_set)(int64_t unix_sec);                    /* POST /time：App 用手机时间对时 */
    bool (*time_synced)(void);                             /* 时间可信（NTP 同步过或 RTC 有效） */
    bool deepseek_speech_only;
} kapi_host_t;
const char *kapi_voice_missing(void);                      /* r4.3.2：NULL = 语音就绪；否则缺的项（kp_voice_missing） */
void kapi_voice_recheck(void);                             /* 语音相关配置变了：就绪状态变化时推 voice.ready */
void kapi_voice_migrate(void);                             /* 开机一次：x_asr / x_tts 未写过时采用 speech.json 的值 */
void kapi_time_changed(const char *source);                /* 推 time.changed（NTP 首次同步成功时宿主调用） */
#define KAPI_APP_RECONNECT_S 600

void kapi_init(const kapi_host_t *h);
/* Selecting a local built-in decoration is also an explicit request to take off the custom layer. */
bool kapi_wardrobe_use_builtin(void);
bool kapi_wardrobe_use_custom(int slot, uint32_t seen_rev);
int  kapi_client_count(void);                            /* 已配对手机数（0..4） */

typedef struct {
    const char *method, *path, *query;   /* path 不含 ?；query 不含 ?（可为 NULL） */
    const char *body; size_t body_len;
    const char *auth;                    /* Authorization 头 */
    const char *confirm;                 /* X-Kobi-Confirm 头 */
    const char *proto;                   /* r4.1：X-Kobi-Proto 头（"1.1" = 新客户端；空 = App 1.0.1） */
} kapi_req_t;
typedef struct {
    int status;
    char *body; size_t len;              /* malloc，调用者 free */
    const char *ctype;                   /* 默认 application/json */
    char xsize[24];                      /* 非空时加 X-Kobi-Size 头 */
    char xh[320];                        /* r4.3：额外响应头，每行 "Name: value\n"（Content-Disposition、X-Kobi-Sha256 …） */
} kapi_resp_t;
void kapi_handle(const kapi_req_t *rq, kapi_resp_t *rs);
/* r4.2：设备内部请求（AI 工具执行器）：不需要令牌，按 1.2 客户端处理，事件 source 记为 "ai"。
 * 返回状态码；*resp（可空）为解析后的响应体（调用者 cJSON_Delete）。只能在 UI 线程调用 */
int  kapi_internal(const char *method, const char *path, const char *query, const char *body, cJSON **resp);
int64_t kapi_now(void);
void kapi_r42_reapply(void);                         /* 宿主 kbub_init / kenv_init 之后调用：把设置再推给各模块 */
bool kapi_token_ok(const char *auth_or_token);           /* WebSocket 鉴权（?token=） */
/* 需要在 HTTP 任务里（不在 UI 线程）处理的路径（目前只有天气搜索） */
bool kapi_path_offthread(const char *path);

/* 事件 */
uint32_t kapi_seq(void);
char *kapi_events_json(uint32_t since);                  /* {"seq","events":[…],"dropped"}，调用者 free */
const char *kapi_event_at(uint32_t seq);                 /* 单条事件 JSON（WebSocket 推送用），不存在 NULL */
void kapi_emit(const char *type, cJSON *data);           /* 接管 data */
/* 设备侧任何设置保存后调用（kui_settings_save 等）：与上次快照比较，推 settings.changed（source=device|voice） */
void kapi_sync(const char *source);
/* Local UI thread only: changes share the App's settings and provider records.
 * voice/key NULL = keep; key "" clears only the explicit key, never the inherited LLM key. */
bool kapi_local_deepseek_speech(int kind, const char *voice, const char *key);
void kapi_local_llm_saved(void);

/* 设备侧改了某集合（便签、日程页保存）：重新扫描并推 *.changed */
void kapi_touch(const char *coll);
/* 每秒调用：闹钟到点、定时勿扰 */
void kapi_tick(void);
bool kapi_dnd_now(void);                                 /* 手动勿扰或定时勿扰时段内 */
bool kapi_night_now(void);                               /* 夜间休眠时段内（r4.3：nightSleep 或 power.nightMode 开启且在时段内） */
bool kapi_night_window(void);                            /* r4.3：只看 kobi.nightFrom/nightTo 时段 */
void kapi_chats_changed(uint32_t id, const char *op);
int  kapi_chats_rotate(void);                             /* r4.3：宿主保存会话后调用；返回轮转删除的会话数 */    /* r4.3：设备侧会话变化（新建 / 追加 / 删除 / 摘要 / 轮转）→ 推 chats.changed */

/* 记忆：设备端 AI 生成后写入 */
bool kapi_star_add(const char *what, const char *summary, const char *fun, int importance, const char *src_title, const char *src_chat, const char *status);
bool kapi_dream_add(const char *title, const char *body, const char *inspired, const char *mood, const char *src_chat);
cJSON *kapi_stars_kept(void);                            /* 已保留星星数组（对话时带入记忆），调用者 cJSON_Delete */
int64_t kapi_last_dream_ts(void);
int kapi_alarm_count(void);
cJSON *kapi_alarms_list(void);                           /* 设备时钟页用 */
bool kapi_alarm_set_enabled(const char *id, bool on);
bool kapi_alarm_delete(const char *id);
bool kapi_alarm_add(const char *hhmm, const char *label, const char *repeat);

/* ---------- r4.1 ---------- */
/* 统一任务回执：机身确认结果（设备确认框按钮回调）；宿主完成异步任务（ai_test / memory_extract / dream_generate / selftest / wifi_connect） */
void kapi_confirm(const char *task_id, bool yes);
void kapi_task_done(const char *kind, bool ok, const char *code, const char *msg, cJSON *result);   /* 接管 result */
/* r4.2 正式 OTA（设备从更新源拉取）：stage 1 下载中 2 安装完成将重启 -1 失败；同时发 "ota" 事件（source:"pull"） */
void kapi_ota_pull_progress(int stage, int pct, const char *msg);
/* 默认更新源为 CDN 上的签名清单 */
#define KOBI_OTA_SOURCE_PAGE "https://github.com/king0929zion/kobi-fw/releases"
#define KOBI_OTA_DEFAULT_URL "https://cdn.jsdelivr.net/gh/king0929zion/kobi-fw@ota/cdn.json"
const char *kapi_ota_url(void);                            /* 设置里的更新源，空 = 官方更新源 */
/* 配对窗口（机身「配对新手机」）：没有已配对手机时总是开着；有时需在机身打开，限时 */
void kapi_pair_window_open(int sec);
void kapi_pair_window_close(void);
bool kapi_pair_window_is_open(void);
int  kapi_pair_window_left(void);                        /* 剩余秒数（没有已配对手机时 -1 = 不限时） */
const char *kapi_pair_client_name(void);                 /* 正在配对的手机名（配对码浮层显示），没有 NULL */
const char *kapi_boot_id(void);                          /* 每次开机随机 8 位十六进制（事件序号回卷时 App 据此全量对账） */
bool kapi_dreams_full_favorites(char *oldest_id, size_t cap);   /* 满 60 且全是收藏（自动生成暂停） */
int64_t kapi_alarm_next_after(const cJSON *alarm, int64_t from); /* 按本地日历（含夏令时）算 from 之后的下次响铃；0 = 不会响 */
/* 集合读档状态（测试与设备页用）：0 新建 1 正常 2 从备份读出 3 损坏 4 I/O 失败 */
enum { KAPI_CL_NEW = 0, KAPI_CL_OK, KAPI_CL_BAK, KAPI_CL_CORRUPT, KAPI_CL_IO };
int  kapi_coll_state(const char *coll);
/* 开机：恢复中断的恢复（按日志回滚）—— kapi_init 里自动调用 */

#if defined(KOBI_SIM) || defined(KAPI_TEST)
const char *kapi_debug_pair_code(void);
const char *kapi_debug_pending_confirm(void);            /* 正在等机身确认的任务 id（测试替身按下「确认」用） */   /* 仅模拟器/主机测试：当前屏幕配对码 */
#endif

/* 加密小工具（kapi_crypto.c，可单测） */
void kc_sha256(const void *d, size_t n, uint8_t out[32]);
void kc_hmac(const uint8_t *key, size_t kn, const void *d, size_t n, uint8_t out[32]);
void kc_pbkdf2(const char *pw, const uint8_t *salt, size_t sn, int iters, uint8_t out[32]);
int  kc_b64enc(const uint8_t *in, size_t n, char *out, size_t cap, bool url);
int  kc_b64dec(const char *in, uint8_t *out, size_t cap);   /* 标准与 url 两种都认；失败 -1 */
cJSON *kc_seal(const uint8_t key[32], const char *text);
char *kc_unseal(const uint8_t key[32], const cJSON *sealed);  /* 失败 NULL；调用者 free */
uint32_t kc_crc32(uint32_t crc, const void *d, size_t n);

#ifdef __cplusplus
}
#endif
