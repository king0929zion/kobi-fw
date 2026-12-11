/* Kobi OS r4.2：室内温湿度（板载 SHTC3）—— 采样、板载发热补偿、舒适度、24 小时趋势、落盘、缺失判定。纯逻辑，主机可测。
 * 设计见 docs/DESIGN-r4.2.md §2。补偿系数未在真机标定（NOTES 写明不确定性）。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "cJSON.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KENV_SLOT_SEC 600          /* 10 分钟一个点 */
#define KENV_SLOTS 144             /* 24 小时 */
#define KENV_SAMPLE_SEC 30
#define KENV_SAVE_SEC 3600         /* 每小时落盘一次 */
#define KENV_WARM_SEC 1200         /* 开机 20 分钟内补偿仍在逼近 */
#define KENV_MISS_N 3              /* 连续 3 次读失败 = 传感器缺失 */

typedef enum { KENV_UNKNOWN = 0, KENV_OK, KENV_WARMING, KENV_MISSING } kenv_state_t;
typedef enum { KC_COLD = 0, KC_COOL, KC_OK, KC_WARM, KC_HOT } kenv_tlevel_t;
typedef enum { KH_DRY = 0, KH_OK, KH_HUMID } kenv_hlevel_t;

typedef struct {
    bool (*read)(float *t, float *rh);   /* 传感器 */
    int64_t (*now)(void);                /* Unix 秒 */
    uint32_t (*uptime)(void);            /* 开机秒数 */
    int (*brightness)(void);             /* 背光 % */
    const char *(*data_dir)(void);
    void (*alert)(const char *text);     /* 越界持续 30 分钟：冒气泡（宿主再过 kbub 的开关与频率） */
    void (*changed)(void);               /* 当前值或状态变了（页面刷新、事件 env.update） */
} kenv_host_t;
void kenv_init(const kenv_host_t *h);    /* 读回 env24.bin（丢弃 24 小时前的点） */

/* 设置：基础偏移（°C，−5.0..2.0，默认 −1.5）、越界提醒开关 */
void  kenv_set_offset(float c);
float kenv_offset(void);
void  kenv_set_alerts(bool on);

/* 采样（宿主每 30 秒调用；拖动/转场中可推迟）；返回本次读数是否有效 */
bool kenv_sample(void);
/* 是否该落盘（脏且距上次 ≥ 1 小时）；kenv_save 原子写 <data>/env24.bin */
bool kenv_should_save(void);
bool kenv_save(void);

/* 读当前 */
kenv_state_t kenv_state(void);
bool  kenv_present(void);                 /* 不是 MISSING / UNKNOWN */
bool  kenv_now(float *t, float *rh);      /* 补偿后的最新值 */
bool  kenv_raw(float *t, float *rh);
float kenv_offset_eff(void);              /* 本次实际减去的总量（负数） */

/* 纯函数（单测） */
float kenv_comp_temp(float raw_t, float base_offset, int brightness, uint32_t uptime_s);
float kenv_comp_rh(float raw_rh, float raw_t, float t);
kenv_tlevel_t kenv_tlevel(float t);
kenv_hlevel_t kenv_hlevel(float rh);
const char *kenv_comfort_text(float t, float rh, char *out, size_t cap);   /* 「舒适」「偏暖 · 干燥」 */
const char *kenv_level_id(float t, float rh);                              /* comfortable / cold / … / dry / humid（取更严重一项） */

/* 24 小时：最高最低、趋势；history 点（升序）。返回点数 */
typedef struct { int64_t ts; float t; float rh; } kenv_pt_t;
int  kenv_points(kenv_pt_t *out, int max, int hours);
bool kenv_day(float *tmin, float *tmax, float *hmin, float *hmax);
int  kenv_trend(void);                    /* 1 上升 / −1 下降 / 0 平稳 */

cJSON *kenv_json(void);                   /* GET /api/v1/env */
cJSON *kenv_history_json(int hours);      /* GET /api/v1/env/history */

/* 序列化（测试与落盘共用） */
size_t kenv_serialize(uint8_t *buf, size_t cap);
int    kenv_deserialize(const uint8_t *buf, size_t len, int64_t now);   /* 返回读入点数，格式错 −1 */
void   kenv_reset(void);                  /* 测试用：清空 */
uint32_t kenv_save_count(void);           /* 测试用：落盘次数 */

#ifdef __cplusplus
}
#endif
