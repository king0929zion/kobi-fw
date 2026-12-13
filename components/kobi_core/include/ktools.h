/* Kobi OS r4.2：内置应用的 AI 工具（function calling）统一注册表 —— 纯逻辑、无 LVGL / ESP-IDF 依赖，主机可测。
 * 同一张表：下发给模型（OpenAI tools 风格 JSON Schema / Anthropic / Gemini 由 kprov 转换）、App 协议（GET /api/v1/tools、POST /tools/call）、
 * 降级文本协议（不支持 tools 的模型：<<tool 名称 {JSON}>>）。破坏性工具先机身确认再执行。设计见 docs/DESIGN-r4.2.md §1。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "cJSON.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef enum { KT_R = 0, KT_W = 1, KT_D = 2 } kt_perm_t;           /* 只读 / 写 / 破坏性 */
enum {
    KTF_CONFIRM = 1,       /* 执行前必须机身确认 */
    KTF_NO_AI = 2,         /* 不下发给模型 */
    KTF_NO_APP = 4,        /* 不对 App 开放 */
    KTF_CONFIRM_OFF = 8,   /* 仅当参数 on=false 时需要确认（关 Wi-Fi） */
};
typedef enum { KT_BY_AI = 0, KT_BY_VOICE = 1, KT_BY_APP = 2 } kt_caller_t;

/* params：紧凑参数描述，参数之间用 ';' 分隔，每个参数 "名:类型:必填:约束:说明"
 *   类型 i 整数（约束 lo..hi）、s 字符串（约束 字数 lo..hi）、b 布尔、e 枚举（约束 a|b|c）、t 时间 HH:MM、d 日期 YYYY-MM-DD
 *   必填 1/0。约束可空。 */
typedef struct { const char *name, *app, *desc, *params; uint8_t perm, flags; } ktool_def_t;

int  ktools_count(void);
const ktool_def_t *ktools_at(int i);
const ktool_def_t *ktools_find(const char *name);
bool ktools_ai_visible(const ktool_def_t *t);
bool ktools_app_allowed(const ktool_def_t *t);
const char *ktools_perm_name(int perm);          /* read / write / destructive */

/* JSON Schema（parameters 对象）。调用者 cJSON_Delete */
cJSON *ktools_schema(const ktool_def_t *t);
/* OpenAI chat/completions 的 tools 数组（只含下发给模型的工具）。调用者 free */
char *ktools_openai_json(void);
/* GET /api/v1/tools 的 items 数组 */
cJSON *ktools_list_json(void);
#define KTOOLS_REV 2
/* 非 NULL 表示 App 开发者工具允许打开的公开页面；不含设置、内部路由或语音入口。 */
const char *ktools_dev_page_label(const char *page);

/* 参数校验：返回 true；失败时 field 写入出错的参数名（未知参数也报它的名字），msg 一句原因 */
bool ktools_validate(const ktool_def_t *t, const cJSON *args, char *field, size_t fcap, char *msg, size_t mcap);
bool ktools_needs_confirm(const ktool_def_t *t, const cJSON *args);

/* ---------- 执行 ---------- */
/* 执行器（宿主注册）：成功返回 true；out 是结果对象（执行器往里加字段；失败时加 error/message） */
typedef bool (*kt_exec_fn)(const ktool_def_t *t, const cJSON *args, cJSON *out, kt_caller_t by);
/* 确认框：id 非空 = 弹出（text 为一句中文说明）；id 为 NULL = 收起 */
typedef void (*kt_confirm_fn)(const char *id, const char *text);
/* 调用完成（含确认后执行 / 取消 / 超时）：给协议任务回执用；result 为完整结果 JSON 文本 */
typedef void (*kt_done_fn)(const char *id, int status, const char *result_json);
/* 事件：tool.called */
typedef void (*kt_event_fn)(const char *name, kt_caller_t by, bool ok, const char *err);
typedef struct {
    kt_exec_fn exec;           /* 设备类 + 数据类（ktools_exec_default 处理数据类，其余转宿主） */
    kt_confirm_fn confirm;
    kt_done_fn done;
    kt_event_fn event;
    int64_t (*now)(void);      /* 秒；确认超时用 */
} kt_host_t;
void ktools_init(const kt_host_t *h);

typedef enum {
    KT_OK = 0,             /* 已执行（结果里 ok 可能为 false：业务失败） */
    KT_AWAIT = 1,          /* 等机身确认（*id_out 为确认 id） */
    KT_E_UNKNOWN = -1, KT_E_FORBIDDEN = -2, KT_E_ARGS = -3, KT_E_BUSY = -4, KT_E_OFF = -5,
} kt_status_t;
/* 调用：args_json 可为 NULL（= {}）。*result_json 由调用者 free（总是非空：错误时是 {"ok":false,"error":…}）。
 * id_out（≥12 字节）在 KT_AWAIT 时写入确认 id */
kt_status_t ktools_call(kt_caller_t by, const char *name, const char *args_json, char **result_json, char *id_out);
/* 用户在机身上确认 / 取消（UI 线程调用）；返回 false 表示没有这个待确认项 */
bool ktools_confirm(const char *id, bool yes);
const char *ktools_pending_id(void);            /* 当前待确认 id 或 NULL */
void ktools_tick(void);                          /* 每秒调用：确认 60 秒超时 */
#define KTOOLS_CONFIRM_SEC 60
#define KTOOLS_RESULT_MAX 1200                   /* 回填给模型的结果上限（字节，超出截断为 {"ok":…,"truncated":true}） */
void ktools_set_enabled(bool on);                /* ai.tools 总开关（只影响 AI / 语音调用） */
bool ktools_enabled(void);

/* ---------- 降级：不支持 tools 的模型 ---------- */
/* 附加到系统提示的工具说明（调用者 free） */
char *ktools_fallback_prompt(void);
/* 在模型输出里找一行 <<tool 名称 {JSON}>>：找到返回 true，name/args 写入（args 调用者 free），
 * start / end 为这一行在 text 中的范围（含换行），供界面隐藏 */
bool ktools_fallback_parse(const char *text, char *name, size_t ncap, char **args, size_t *start, size_t *end);

/* 数据类工具的默认执行器（ktools_exec.c：闹钟/便签/日程/设置/Wi-Fi/天气/计算器/温湿度/气泡，经 kapi 内部请求）；
 * 界面状态类（计时器、番茄钟、打开页面、画板/语音备忘概况）交给 ui 回调 */
typedef bool (*kt_ui_fn)(const char *name, const cJSON *args, cJSON *out);
void ktools_exec_set_ui(kt_ui_fn f);
bool ktools_exec_default(const ktool_def_t *t, const cJSON *args, cJSON *out, kt_caller_t by);

/* 一句中文的确认文案（"删除便签「买菜」？"），写入 out */
void ktools_confirm_text(const ktool_def_t *t, const cJSON *args, kt_caller_t by, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
