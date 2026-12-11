/* Kobi OS r4.2：桌面消息气泡调度（纯逻辑）—— 来源、频率上限、勿扰与夜间静默、队列、AI 小念头限频。
 * 界面（kobi_ui/bubble.c）只负责画和手势；是否显示、显示多久都由这里决定。设计见 docs/DESIGN-r4.2.md §3。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "cJSON.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef enum { KB_SRC_SCHED = 0, KB_SRC_ENV, KB_SRC_WEATHER, KB_SRC_THOUGHT, KB_SRC_APP, KB_SRC_AI, KB_SRC_MOOD, KB_SRC_N } kb_src_t;   /* r4.3：mood 情绪气泡 */
typedef enum { KB_QUEUED = 0, KB_SHOWN, KB_DISMISSED, KB_EXPIRED, KB_TAPPED, KB_DROPPED } kb_state_t;
typedef enum { KB_FREQ_LOW = 0, KB_FREQ_NORMAL = 1, KB_FREQ_HIGH = 2 } kb_freq_t;
/* 静默原因（宿主判断）：0 = 可以显示 */
enum { KB_Q_NONE = 0, KB_Q_DND, KB_Q_NIGHT, KB_Q_SCREEN_OFF, KB_Q_NOT_DESK, KB_Q_BOOT, KB_Q_BUSY_UI };

#define KB_TEXT_MAX 60         /* 字（码点） */
#define KB_QUEUE_MAX 3
#define KB_RECENT_MAX 20
typedef struct {
    char id[12];
    char text[KB_TEXT_MAX * 4 + 4];
    uint8_t src, state; bool important;
    int64_t at;                /* 提交时间 */
    int64_t shown_at;
    int ttl;                   /* 秒 */
    char page[16];             /* 点击跳转（空 = 展开全文） */
} kb_item_t;

typedef struct {
    int64_t (*now)(void);
    int  (*quiet)(void);                      /* KB_Q_*（勿扰、夜间、息屏、不在桌面、开机 10 秒内、正在拖动） */
    void (*show)(const kb_item_t *it);        /* 画出来 */
    void (*hide)(const char *id, int how);    /* 收起（how = KB_DISMISSED / KB_EXPIRED / KB_TAPPED） */
    void (*event)(const char *type, const kb_item_t *it, const char *how);   /* bubble.shown / bubble.dismissed */
    uint32_t (*rand)(void);
} kb_host_t;
void kbub_init(const kb_host_t *h);

typedef struct { bool enabled; int freq; bool quiet_night; bool src[KB_SRC_N]; } kb_cfg_t;
void kbub_cfg_defaults(kb_cfg_t *c);
void kbub_set_cfg(const kb_cfg_t *c);
const kb_cfg_t *kbub_cfg(void);

/* 每小时 / 每天上限与最小间隔（秒）；AI 念头间隔（秒） */
int kbub_per_hour(int freq);
int kbub_per_day(int freq);
int kbub_min_gap(int freq);
int kbub_thought_gap(int freq);

/* 提交。返回条目（只读，生命期到下次调用前）；文字不合法返回 NULL。
 * why（可空）："" = 已显示；否则 disabled / source_off / rate / quiet / busy / bad（queued 时 *queued=true） */
const kb_item_t *kbub_post(int src, const char *text, int ttl, bool important, const char *page, char *why, size_t wcap);
const kb_item_t *kbub_post2(int src, const char *text, int ttl, bool important, const char *page, char *why, size_t wcap, bool *queued);
/* 每秒调用：到时收起、静默解除后显示排队项 */
void kbub_tick(void);
/* 界面回报：轻点 / 横滑 / 被导航打断；id 不是当前条目返回 false */
bool kbub_dismiss(const char *id, int how, const char *how_text);
const kb_item_t *kbub_current(void);
/* AI 小念头：现在能不能生成（已配置 AI 由宿主判断） */
bool kbub_thought_due(void);
void kbub_thought_mark(void);              /* 开始生成时调用（生成失败也算，避免频繁重试） */

cJSON *kbub_json(void);                    /* GET /api/v1/bubbles */
int  kbub_shown_last_hour(void);           /* 测试用 */
void kbub_reset(void);                     /* 测试用 */
const char *kbub_src_name(int src);
const char *kbub_state_name(int st);

#ifdef __cplusplus
}
#endif
