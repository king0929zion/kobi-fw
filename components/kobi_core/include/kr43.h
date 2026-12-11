/* Kobi OS r4.3 纯逻辑（主机可测）：息屏与夜间（kpower）、情绪状态机（kmood）、人设与称呼（kpersona）、
 * 上下文组装与摘要（kctx）、崩溃转储脱敏与摘要（kcrash）。设计见 docs/DESIGN-r4.3.md，协议见 protocol/CHANGES-r4.3.md。
 * 所有运行时缓冲由调用者分配（设备上走 PSRAM），本模块无静态大缓冲。 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* ===================== 息屏与夜间（§1） ===================== */
typedef enum { KP_ACTIVE, KP_DIM, KP_OFF, KP_NIGHT, KP_NIGHT_WAKE, KP_RING, KP_N } kp_state_t;
typedef enum { KP_POSE_NORMAL, KP_POSE_SLEEP, KP_POSE_GROGGY } kp_pose_t;
typedef struct {
    int  dim_after_min;      /* 0 = 不暗屏；1/2/5/10 */
    bool night_mode;         /* power.nightMode */
    int  night_level;        /* 1..10 % */
    int  night_wake_s;       /* 15/30/60 */
    int  screen_off_s;       /* display.screenOffSec，0 = 从不 */
    int  brightness;         /* display.brightness 8..100 */
    bool night_sleep;        /* kobi.nightSleep（r4.0：时段内熄屏） */
    int  night_from, night_to;   /* 分钟 0..1439，可跨零点 */
} kp_cfg_t;
typedef struct {
    uint32_t now_ms, last_act_ms;   /* 最近一次触摸 / 用户操作 */
    int  local_min;                 /* 本地时间的分钟 0..1439 */
    bool ringing;                   /* 闹钟 / 计时 / 日程到点正在提示 */
    bool keep_on;                   /* 计时常亮生效中 */
    bool forced_off;                /* BOOT 键 / 用户手动熄屏 */
} kp_in_t;
typedef struct { kp_state_t st; int backlight; bool swallow_touch; kp_pose_t pose; } kp_out_t;
void kpower_cfg_defaults(kp_cfg_t *c);
bool kpower_in_window(int from, int to, int now_min);       /* 与 kapi_in_window 相同语义（from==to 视为空） */
/* 根据上一状态计算本时刻状态。prev_wake_ms = 最近一次「从暗屏/夜间被唤醒」的时刻（0 = 无） */
kp_state_t kpower_eval(const kp_cfg_t *c, const kp_in_t *in, kp_state_t prev, uint32_t prev_wake_ms, kp_out_t *out);
const char *kpower_state_id(kp_state_t s);   /* "active" "dim" "off" "night" "night_wake" "ring" */
bool kpower_night_quiet(const kp_cfg_t *c, int now_min);   /* 气泡 / 情绪的夜间静默：(nightSleep || nightMode) && 在时段内 */

/* ===================== 情绪状态机（§5） ===================== */
typedef enum { KM_CALM, KM_HAPPY, KM_CURIOUS, KM_BORED, KM_SLEEPY, KM_SLEEPING, KM_SHY, KM_N } km_state_t;
typedef enum { KM_EV_TOUCH, KM_EV_CHAT, KM_EV_NOTIFY, KM_EV_APP } km_ev_t;
typedef enum { KM_BUB_NONE, KM_BUB_REUNION, KM_BUB_BORED, KM_BUB_MORNING, KM_BUB_N } km_bub_t;
typedef enum { KM_CAUSE_NONE, KM_CAUSE_TOUCH, KM_CAUSE_CHAT, KM_CAUSE_IDLE, KM_CAUSE_NIGHT, KM_CAUSE_REUNION, KM_CAUSE_POKE, KM_CAUSE_NOTIFY, KM_CAUSE_APP } km_cause_t;
typedef struct { bool enabled; int level; int sleep_idle_min; } km_cfg_t;      /* level 0 low 1 normal 2 high */
typedef struct {
    km_state_t st; km_cause_t cause; int64_t since; bool excited;
    int64_t last_inter;          /* 最近一次互动（触摸 / 对话），Unix 秒；0 = 开机后还没有 */
    int64_t pokes[6]; int npk;   /* 最近 6 次触摸时刻（连戳判定） */
    int64_t bub_last[KM_BUB_N];  /* 每类情绪气泡最近一次（6 小时一次） */
    int last_morning_yday;       /* 今天是否已道过早安 */
    km_bub_t pending;            /* 待冒的情绪气泡（由宿主取走） */
} km_t;
typedef struct { int64_t now; int idle_s; bool night; bool dnd; bool paused; bool on_desktop; int hour; int yday; } km_ctx_t;
void kmood_init(km_t *m, int64_t now);
void kmood_event(km_t *m, const km_cfg_t *c, const km_ctx_t *x, km_ev_t ev);
void kmood_tick(km_t *m, const km_cfg_t *c, const km_ctx_t *x);
km_bub_t kmood_take_bubble(km_t *m);
const char *kmood_state_id(km_state_t s);
const char *kmood_cause_id(km_cause_t c);
/* 引擎表情 id；calm 返回 base（用户设的默认表情） */
const char *kmood_expr(const km_t *m, const char *base);
/* 情绪气泡文字（固定模板，不含事实）；call 为空时省略称呼。返回写入字节数 */
int kmood_bubble_text(km_bub_t b, const char *call, char *out, size_t cap);
int kmood_bored_after_s(const km_cfg_t *c);   /* 进入「无聊」所需闲置秒数（≥ 打盹阈值时返回 0 = 不进入） */

/* ===================== 人设与称呼（§3） ===================== */
enum { KPS_NATURAL, KPS_BRIEF, KPS_PLAYFUL, KPS_FORMAL, KPS_CLASSICAL, KPS_N };
typedef struct { const char *name; int personality; int style; const char *call; const char *persona; bool emoji; int reply_lang; } kpersona_t;
/* 生成系统提示（含 [emo:] 标记约定与语言要求）。返回写入字节数（截断时保证 UTF-8 完整） */
int kpersona_build(const kpersona_t *p, char *out, size_t cap);
/* 校验称呼：去首尾空白后 0..12 码点、无控制字符 / 换行 / 花括号。合法时写 out 并返回 true */
bool kpersona_call_valid(const char *in, char *out, size_t cap);

/* ===================== 上下文组装与摘要（§2） ===================== */
int  kctx_cps(const char *s);                     /* UTF-8 码点数 */
typedef struct { const char *text; bool ai; } kc_msg_t;
typedef struct {
    int first;            /* 本轮带入的最早消息下标 */
    bool need_sum;        /* 回复完成后需要（重新）摘要 */
    int sum_from, sum_to; /* 待摘要的消息区间 [from, to)；to 指向一条用户消息或末尾保留区起点 */
} kc_plan_t;
/* covered = 已被摘要覆盖的条数（下标 < covered 的消息不再直接带入）；budget = 码点预算；sum_cps = 现有摘要码点数 */
void kctx_plan(const kc_msg_t *m, int n, int covered, int budget, int sum_cps, kc_plan_t *out);
/* 摘要校验：0 合格；1 空；2 超长（>600 码点）；3 含链接；4 套话 */
int  kctx_sum_check(const char *s);
/* 生成摘要请求的 messages JSON（system + user），调用者 free */
char *kctx_sum_messages(const char *old_sum, const kc_msg_t *m, int from, int to);
/* 星星召回：返回选中条数，idx 按分数降序。stars[i] 为 summary 文本 */
typedef struct { const char *text; int importance; int64_t at; } kc_star_t;
int  kctx_pick_stars(const kc_star_t *s, int n, const char *query, int topk, int budget_cps, int64_t now, int *idx);
/* 组装 messages JSON：system（persona_sys + 记忆 + 摘要）+ 最近消息（plan.first 起） */
char *kctx_build(const char *persona_sys, const char *const *mem, int nmem, const char *summary, const kc_msg_t *m, int n, int first);

/* ===================== 崩溃转储（§6） ===================== */
/* 在 buf 中把每个 secret（长度 ≥ 6）的出现处覆盖为 '*'，并把 Bearer / Authorization: / x-api-key: / api-key= 之后到行尾（或 NUL / 最多 200 字节）覆盖。返回覆盖处数 */
int  kcrash_redact(uint8_t *buf, size_t n, const char *const *secrets, int ns);
/* 设备下载的是 ESP-IDF 闪存转储原样：24 字节头（data_len 等）+ ELF + 4 字节 CRC32（CONFIG_ESP_COREDUMP_CHECKSUM_CRC32，覆盖头 + ELF）。
 * esp-coredump 解析前会核对这个 CRC，所以脱敏后必须重算：kcrash_redact_image 只在 ELF 区内覆盖、不碰头和校验字，
 * 原 CRC 正确时重算并写回（*crc = 1）；原 CRC 就不对 → 照样脱敏但不重算（*crc = -1，不替坏数据「洗白」）；
 * 不是这种布局（例如裸 ELF）→ 整块脱敏（*crc = 0）。返回覆盖处数 */
#define KCRASH_HDR_LEN 24
int  kcrash_redact_image(uint8_t *buf, size_t n, const char *const *secrets, int ns, int *crc);
typedef struct { char task[16]; uint32_t pc; uint32_t cause; uint32_t bt[16]; int nbt; bool bt_corrupted; uint8_t elf_sha[16]; } kcrash_sum_t;
const char *kcrash_cause_text(uint32_t mcause);
/* 摘要 → JSON 对象字符串（不含内存内容），调用者 free */
char *kcrash_summary_json(const kcrash_sum_t *s);

#ifdef __cplusplus
}
#endif
