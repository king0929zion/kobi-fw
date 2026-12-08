/* Kobi OS r4.1 纯逻辑（评审《Kobi 需要修复与改进》的固件侧修复里能脱离 LVGL / ESP-IDF 单测的部分）。
 * 主机测试：tests/test_r41.c。界面层（components/kobi_ui）与宿主（main/）只调用这里的函数做决定。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <time.h>
#include "kobi_r3.h"
#include "cJSON.h"
#ifdef __cplusplus
extern "C" {
#endif

/* ---------- 日程：新建时的默认值（评审 2·日程） ----------
 * 当天新建（或没选日期）：开始时间 = 现在的整点 + 1 小时，按完整时间计算（23:40 → 次日 00:00）；
 * 明确选了别的日期：保留该日期，时间取 (现在小时 + 1) 的整点（23 点 → 00:00，仍是所选日期）。
 * 提醒默认值 = sched.remindLead（0/5/10/15/30/60；其他值按 10）。 */
void sch_new_default(const struct tm *now, int sel_y, int sel_m, int sel_d, int remind_lead, sch_ev_t *out);

/* ---------- 画板作品：最新的排最前（评审 2·画板） ----------
 * 按 ts 降序、ts 相同按 id 降序，把下标写进 idx（最多 max 个），返回个数 */
int arts_order(const cJSON *arts, int *idx, int max);

/* ---------- 自动提炼记忆：按「成功处理到哪条消息」记账（评审 2·自动提炼记忆） ---------- */
typedef struct { uint32_t sess; int upto; } mx_mark_t;
enum { MX_OK_ITEMS = 0, MX_OK_EMPTY, MX_ERR_NET, MX_ERR_PARSE, MX_ERR_CFG };
/* 会话 sess 现有 n 条消息；离上次成功处理新增 ≥ min_new 条才自动提炼。from = 本次从第几条开始（只提炼新内容） */
bool mx_should_auto(uint32_t sess, int n, const mx_mark_t *m, int min_new, int *from);
/* 提炼结果：成功（有条目或空数组）才把记账推进到 upto；网络 / 解析错误不推进，可重试 */
void mx_on_result(mx_mark_t *m, uint32_t sess, int upto, int result);
/* 本次实际送给模型的消息窗口：[from, n) 里最后 max_msgs 条 */
int  mx_window_start(int from, int n, int max_msgs);

/* ---------- AI 连接自检：每个出口都写终态，步骤只展示实际测过的（评审 2·AI 连接自检） ---------- */
enum { AT_WAIT = 0, AT_RUN, AT_PASS, AT_FAIL, AT_SKIP };
enum { AT_CHAT = 0, AT_VOICE = 1 };
typedef struct { bool running, has_ok, ok; int target; int st[3]; char d[3][72]; } aitest_t;
void aitest_start(aitest_t *t, int target);
/* 对话测试结束：err 0 成功；1 网络 / 超时；2 鉴权；3 模型或其他 */
void aitest_finish_chat(aitest_t *t, int err, const char *why);
/* 语音测试结束：识别、合成各自 AT_PASS / AT_FAIL / AT_SKIP，why_stt / why_tts 给失败原因 */
void aitest_finish_voice(aitest_t *t, int net, int stt, int tts, const char *why_stt, const char *why_tts);
/* 没能开始（缺 Key、录音不可用……）：step 那一步失败、其后跳过，立即终态 */
void aitest_abort(aitest_t *t, int step, const char *why);
cJSON *aitest_json(const aitest_t *t);   /* GET /ai/test 的形状 */

/* ---------- 开机与升级：OTA 健康确认（评审 2·开机与升级） ---------- */
typedef struct { uint32_t ui_age_ms; bool data_mounted, data_rw_ok; bool imu_ok, env_ok, rtc_ok, audio_ok; } hh_in_t;
enum { HH_DEG_IMU = 1, HH_DEG_ENV = 2, HH_DEG_RTC = 4, HH_DEG_AUDIO = 8 };
typedef struct { bool confirm, reboot; uint32_t degraded; char reason[80]; } hh_out_t;
#define HH_UI_MAX_AGE_MS 5000
void ota_health_decide(const hh_in_t *in, hh_out_t *out);

/* ---------- 管理请求：读请求体的总时限（评审 4·固件管理服务） ----------
 * recv 返回 >0 字节数；KR_TIMEOUT 表示这一次读超时（可重试）；其他 ≤0 为错误。 */
#define KR_TIMEOUT (-3)
typedef int (*kr_recv_fn)(void *ctx, char *buf, size_t n);
typedef uint32_t (*kr_now_fn)(void);
/* 成功返回 len；连接错误 -1；总时限到 / 连续超时次数超过 max_timeouts 返回 -2。不分配内存 */
int kr_read_body(kr_recv_fn rf, void *ctx, kr_now_fn now_ms, char *buf, size_t len, uint32_t total_ms, int max_timeouts);

/* ---------- 跨线程调用的生命周期（评审 1.5）----------
 * HTTP 任务与 UI 线程各持一份引用：UI 侧 kcall_begin() 返回 false 表示已被取消（不做事）；
 * HTTP 侧等待超时调 kcall_cancel()；两边各 kcall_release() 一次，最后一次释放负载（free_fn）。 */
typedef struct kcall kcall_t;
kcall_t *kcall_new(void *payload, void (*free_fn)(void *payload));
void *kcall_payload(kcall_t *c);
bool kcall_begin(kcall_t *c);       /* UI 侧开始前调用 */
void kcall_finish(kcall_t *c);      /* UI 侧做完（结果已写入负载） */
bool kcall_done(kcall_t *c);        /* HTTP 侧：结果是否已就绪 */
void kcall_cancel(kcall_t *c);      /* HTTP 侧：不再等了 */
void kcall_release(kcall_t *c);     /* 每侧恰好一次 */

#ifdef __cplusplus
}
#endif
