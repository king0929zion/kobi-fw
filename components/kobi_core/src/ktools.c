/* Kobi OS r4.2：AI 工具注册表、参数校验、权限、机身确认、Schema 生成、降级解析（纯逻辑） */
#include "ktools.h"
#include "kobi_deco_catalog.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* Keep the wire enum and native confirmation names in a single allowlist. */
#define DEV_PAGES(X) \
    X(clock, "时钟") X(alarms, "闹钟") X(weather, "天气") X(notes, "便签") \
    X(timer, "倒计时") X(calendar, "日历") X(calc, "计算器") X(pomo, "番茄钟") \
    X(draw, "画板") X(vmemo, "语音备忘") X(env, "温湿度") X(maze, "重力迷宫") X(game2048, "2048")
#define DECO_ENUM(id, zh, en) #id "|"
#define DECO_DESC(id, zh, en) #id " " zh "；"
#define PAGE_ENUM(id, label) #id "|"
#define PAGE_LABEL(id, label) if (!strcmp(page, #id)) return label;
const char *ktools_dev_page_label(const char *page)
{
    if (page) { DEV_PAGES(PAGE_LABEL) }
    return NULL;
}
#undef PAGE_LABEL
#define C KTF_CONFIRM
/* 参数类型：i 整数 lo..hi；n 整数枚举 a|b；s 字符串 字数 lo..hi；k id（字符串或整数）；b 布尔；e 枚举；t HH:MM；d YYYY-MM-DD */
static const ktool_def_t T[] = {
    {"alarm_list", "clock", "列出所有闹钟：id、时间、标签、重复、是否开启、下次响铃时间。", "", KT_R, 0},
    {"alarm_add", "clock", "新建闹钟。", "time:t:1::响铃时间 HH:MM（24 小时制）;label:s:0:0..20:标签;repeat:e:0:once|daily|wd|we:重复：once 一次、daily 每天、wd 工作日、we 周末", KT_W, 0},
    {"alarm_set_enabled", "clock", "打开或关闭某个闹钟。", "id:k:1::闹钟 id（先用 alarm_list 查）;on:b:1::true 打开，false 关闭", KT_W, 0},
    {"alarm_delete", "clock", "删除某个闹钟（需要用户在 Kobi 屏幕上确认）。", "id:k:1::闹钟 id", KT_D, C},
    {"alarm_stop", "clock", "停止正在响的闹钟。", "", KT_W, 0},
    {"weather_get", "weather", "读取当前城市的天气：现在、今天最高最低、未来三天、降雨时段。", "", KT_R, 0},
    {"weather_refresh", "weather", "重新获取天气数据。", "", KT_W, 0},
    {"note_list", "notes", "列出或搜索便签：id、标题、摘要、是否置顶。", "query:s:0:0..20:搜索词（可选）;limit:i:0:1..20:最多返回几条，默认 10", KT_R, 0},
    {"note_get", "notes", "读取一条便签的全文。", "id:k:1::便签 id", KT_R, 0},
    {"note_add", "notes", "新建一条便签，第一行作标题。", "text:s:1:1..2000:便签内容;pinned:b:0::是否置顶", KT_W, 0},
    {"note_append", "notes", "在一条便签末尾追加一段文字或一个勾选项。", "id:k:1::便签 id;text:s:1:1..500:追加的内容;check:b:0::true 作为待办勾选项", KT_W, 0},
    {"note_pin", "notes", "置顶或取消置顶一条便签。", "id:k:1::便签 id;on:b:1::true 置顶", KT_W, 0},
    {"note_delete", "notes", "删除一条便签（需要用户在 Kobi 屏幕上确认）。", "id:k:1::便签 id", KT_D, C},
    {"timer_start", "timer", "开始倒计时。给 minutes 或 seconds 之一；都不给则用上次时长继续。", "minutes:i:0:1..180:分钟;seconds:i:0:10..10800:秒", KT_W, 0},
    {"timer_stop", "timer", "停止并重置倒计时。", "", KT_W, 0},
    {"timer_status", "timer", "查询倒计时状态与剩余时间。", "", KT_R, 0},
    {"pomo_start", "pomo", "开始番茄钟当前阶段（专注或休息）。", "", KT_W, 0},
    {"pomo_stop", "pomo", "停止并重置番茄钟当前阶段。", "", KT_W, 0},
    {"pomo_status", "pomo", "查询番茄钟阶段、剩余时间与今天完成的轮数。", "", KT_R, 0},
    {"event_list", "calendar", "列出日程：id、标题、日期、时间、提醒。", "from:d:0::开始日期 YYYY-MM-DD，默认今天;days:i:0:1..31:天数，默认 7", KT_R, 0},
    {"event_add", "calendar", "新建日程。", "title:s:1:1..40:标题;date:d:1::日期 YYYY-MM-DD;time:t:1::时间 HH:MM;remind:n:0:-1|0|5|10|15|30|60:提前几分钟提醒，-1 不提醒;repeat:e:0:none|daily|weekly|monthly:重复", KT_W, 0},
    {"event_delete", "calendar", "删除一条日程（需要用户在 Kobi 屏幕上确认）。", "id:k:1::日程 id", KT_D, C},
    {"calc_eval", "calc", "计算数学表达式（高一范围，角度制），返回精确值和小数。", "expr:s:1:1..120:表达式，例如 sqrt(2)*sin(30)+1/3", KT_R, 0},
    {"draw_list", "draw", "画板作品概况（只读）：数量和最近作品时间。", "", KT_R, 0},
    {"vmemo_list", "vmemo", "语音备忘概况（只读）：条数、时长、转写摘要。", "", KT_R, 0},
    {"device_status", "control", "读取设备状态：音量、亮度、外观、勿扰、Wi-Fi。", "", KT_R, 0},
    {"set_volume", "control", "设置扬声器音量。用户说大声点/小声点时可在当前值上加减 20。", "level:i:1:0..100:音量 0-100", KT_W, 0},
    {"set_brightness", "control", "设置屏幕亮度。", "level:i:1:8..100:亮度 8-100", KT_W, 0},
    {"set_theme", "control", "切换浅色或深色外观。", "mode:e:1:light|dark:外观", KT_W, 0},
    {"set_dnd", "control", "打开或关闭勿扰。", "on:b:1::true 打开勿扰", KT_W, 0},
    {"set_wifi", "control", "打开或关闭 Wi-Fi（关闭会断开 AI，需要用户确认）。", "on:b:1::true 打开", KT_W, KTF_CONFIRM_OFF},
    {"set_decoration", "kobi", "给 Kobi 换角色装饰：" KOBI_DECO_CATALOG(DECO_DESC),
     "name:e:1:" KOBI_DECO_CATALOG(DECO_ENUM) ":装饰", KT_W, 0},
    {"kobi_bubble", "kobi", "让 Kobi 在桌面冒一个消息气泡（有频率上限，可能不显示）。", "text:s:1:1..40:气泡文字", KT_W, KTF_NO_APP},
    {"open_page", "system", "打开某个应用页面。", "page:e:1:clock|alarms|weather|notes|timer|calendar|calc|pomo|draw|vmemo|env|settings:页面", KT_W, KTF_NO_APP},
    {"dev_open_page", "system", "在 Kobi 确认后打开指定应用页面，只做导航。", "page:e:1:" DEV_PAGES(PAGE_ENUM) ":公开页面", KT_W, C | KTF_NO_AI},
    {"env_get", "env", "读取室内温湿度（已补偿板载发热）、舒适度和 24 小时最高最低与趋势。", "", KT_R, 0},
};
#undef C
#undef PAGE_ENUM
#undef DEV_PAGES
#define NT ((int)(sizeof T / sizeof T[0]))

int ktools_count(void) { return NT; }
const ktool_def_t *ktools_at(int i) { return i >= 0 && i < NT ? &T[i] : NULL; }
const ktool_def_t *ktools_find(const char *name) { if (name) for (int i = 0; i < NT; i++) if (!strcmp(T[i].name, name)) return &T[i]; return NULL; }
bool ktools_ai_visible(const ktool_def_t *t) { return t && !(t->flags & KTF_NO_AI); }
bool ktools_app_allowed(const ktool_def_t *t) { return t && !(t->flags & KTF_NO_APP); }
const char *ktools_perm_name(int p) { return p == KT_R ? "read" : p == KT_W ? "write" : "destructive"; }

/* ---------- 参数描述解析 ---------- */
typedef struct { char name[16]; char type; bool req; char spec[128]; char desc[120]; } kp_param_t;
/* 第 idx 个参数；越界返回 false */
static bool param_at(const char *ps, int idx, kp_param_t *o)
{
    const char *p = ps; if (!p || !*p) return false;
    for (int i = 0; i < idx; i++) { p = strchr(p, ';'); if (!p) return false; p++; }
    const char *end = strchr(p, ';'); if (!end) end = p + strlen(p);
    char buf[256]; size_t n = (size_t)(end - p); if (n >= sizeof buf) n = sizeof buf - 1; memcpy(buf, p, n); buf[n] = 0;
    char *f[5] = {0}; int k = 0; char *s = buf;
    while (k < 5) { f[k++] = s; char *c = k < 5 ? strchr(s, ':') : NULL; if (!c) break; *c = 0; s = c + 1; }
    memset(o, 0, sizeof *o);
    snprintf(o->name, sizeof o->name, "%s", f[0] ? f[0] : "");
    o->type = f[1] && f[1][0] ? f[1][0] : 's';
    o->req = f[2] && f[2][0] == '1';
    snprintf(o->spec, sizeof o->spec, "%s", f[3] ? f[3] : "");
    snprintf(o->desc, sizeof o->desc, "%s", f[4] ? f[4] : "");
    return o->name[0] != 0;
}
static bool range(const char *spec, long *lo, long *hi)
{
    const char *d = strstr(spec, ".."); if (!d) return false;
    *lo = strtol(spec, NULL, 10); *hi = strtol(d + 2, NULL, 10); return true;
}
static bool enum_has(const char *spec, const char *v)
{
    size_t n = strlen(v); const char *p = spec;
    while (p && *p) { const char *e = strchr(p, '|'); size_t l = e ? (size_t)(e - p) : strlen(p); if (l == n && !strncmp(p, v, n)) return true; p = e ? e + 1 : NULL; }
    return false;
}
static size_t u8count(const char *s) { size_t n = 0; for (; *s; s++) if (((unsigned char)*s & 0xC0) != 0x80) n++; return n; }
static bool u8ok(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        int n = *p < 0x80 ? 0 : (*p & 0xE0) == 0xC0 ? 1 : (*p & 0xF0) == 0xE0 ? 2 : (*p & 0xF8) == 0xF0 ? 3 : -1;
        if (n < 0 || (n == 1 && *p < 0xC2)) return false;
        p++; for (int i = 0; i < n; i++, p++) if ((*p & 0xC0) != 0x80) return false;
    }
    return true;
}
static bool is_hhmm(const char *s) { return s && strlen(s) == 5 && s[0] >= '0' && s[0] <= '2' && s[1] >= '0' && s[1] <= '9' && s[2] == ':' && s[3] >= '0' && s[3] <= '5' && s[4] >= '0' && s[4] <= '9' && (s[0] - '0') * 10 + s[1] - '0' < 24; }
static bool is_date(const char *s)
{
    if (!s || strlen(s) != 10 || s[4] != '-' || s[7] != '-') return false;
    for (int i = 0; i < 10; i++) if (i != 4 && i != 7 && (s[i] < '0' || s[i] > '9')) return false;
    int m = atoi(s + 5), d = atoi(s + 8); return m >= 1 && m <= 12 && d >= 1 && d <= 31;
}

cJSON *ktools_schema(const ktool_def_t *t)
{
    cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "type", "object");
    cJSON *pr = cJSON_AddObjectToObject(o, "properties"), *rq = cJSON_CreateArray();
    kp_param_t p; long lo, hi;
    for (int i = 0; param_at(t->params, i, &p); i++) {
        cJSON *x = cJSON_AddObjectToObject(pr, p.name);
        switch (p.type) {
        case 'i': cJSON_AddStringToObject(x, "type", "integer"); if (range(p.spec, &lo, &hi)) { cJSON_AddNumberToObject(x, "minimum", lo); cJSON_AddNumberToObject(x, "maximum", hi); } break;
        case 'n': { cJSON_AddStringToObject(x, "type", "integer"); cJSON *e = cJSON_AddArrayToObject(x, "enum"); const char *q = p.spec;
            while (q && *q) { cJSON_AddItemToArray(e, cJSON_CreateNumber(strtol(q, NULL, 10))); q = strchr(q, '|'); if (q) q++; } break; }
        case 'b': cJSON_AddStringToObject(x, "type", "boolean"); break;
        case 'k': cJSON_AddStringToObject(x, "type", "string"); break;
        case 'e': { cJSON_AddStringToObject(x, "type", "string"); cJSON *e = cJSON_AddArrayToObject(x, "enum"); const char *q = p.spec;
            while (q && *q) { const char *z = strchr(q, '|'); char v[24]; size_t l = z ? (size_t)(z - q) : strlen(q); if (l >= sizeof v) l = sizeof v - 1; memcpy(v, q, l); v[l] = 0; cJSON_AddItemToArray(e, cJSON_CreateString(v)); q = z ? z + 1 : NULL; } break; }
        case 't': cJSON_AddStringToObject(x, "type", "string"); cJSON_AddStringToObject(x, "pattern", "^([01][0-9]|2[0-3]):[0-5][0-9]$"); break;
        case 'd': cJSON_AddStringToObject(x, "type", "string"); cJSON_AddStringToObject(x, "pattern", "^[0-9]{4}-[0-9]{2}-[0-9]{2}$"); break;
        default: cJSON_AddStringToObject(x, "type", "string"); if (range(p.spec, &lo, &hi)) { cJSON_AddNumberToObject(x, "minLength", lo); cJSON_AddNumberToObject(x, "maxLength", hi); } break;
        }
        if (p.desc[0]) cJSON_AddStringToObject(x, "description", p.desc);
        if (p.req) cJSON_AddItemToArray(rq, cJSON_CreateString(p.name));
    }
    cJSON_AddItemToObject(o, "required", rq);
    cJSON_AddFalseToObject(o, "additionalProperties");
    return o;
}

char *ktools_openai_json(void)
{
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < NT; i++) {
        if (!ktools_ai_visible(&T[i])) continue;
        cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "type", "function");
        cJSON *f = cJSON_AddObjectToObject(x, "function");
        cJSON_AddStringToObject(f, "name", T[i].name); cJSON_AddStringToObject(f, "description", T[i].desc);
        cJSON_AddItemToObject(f, "parameters", ktools_schema(&T[i]));
        cJSON_AddItemToArray(a, x);
    }
    char *s = cJSON_PrintUnformatted(a); cJSON_Delete(a); return s;
}

cJSON *ktools_list_json(void)
{
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < NT; i++) {
        cJSON *x = cJSON_CreateObject();
        cJSON_AddStringToObject(x, "name", T[i].name); cJSON_AddStringToObject(x, "app", T[i].app); cJSON_AddStringToObject(x, "description", T[i].desc);
        cJSON_AddItemToObject(x, "parameters", ktools_schema(&T[i]));
        cJSON_AddStringToObject(x, "perm", ktools_perm_name(T[i].perm));
        cJSON_AddBoolToObject(x, "confirm", (T[i].flags & (KTF_CONFIRM | KTF_CONFIRM_OFF)) != 0);
        cJSON_AddBoolToObject(x, "ai", ktools_ai_visible(&T[i])); cJSON_AddBoolToObject(x, "app", ktools_app_allowed(&T[i]));
        cJSON_AddItemToArray(a, x);
    }
    return a;
}

static bool vfail(char *field, size_t fc, char *msg, size_t mc, const char *f, const char *m) { if (fc) snprintf(field, fc, "%s", f); if (mc) snprintf(msg, mc, "%s", m); return false; }
bool ktools_validate(const ktool_def_t *t, const cJSON *args, char *field, size_t fc, char *msg, size_t mc)
{
    if (fc) field[0] = 0; if (mc) msg[0] = 0;
    if (args && !cJSON_IsObject(args)) return vfail(field, fc, msg, mc, "args", "参数必须是对象");
    const cJSON *it;
    kp_param_t p; long lo, hi;
    cJSON_ArrayForEach(it, args) {   /* 未知参数一律拒绝 */
        bool known = false;
        for (int i = 0; param_at(t->params, i, &p); i++) if (!strcmp(p.name, it->string)) known = true;
        if (!known) return vfail(field, fc, msg, mc, it->string, "没有这个参数");
    }
    for (int i = 0; param_at(t->params, i, &p); i++) {
        const cJSON *v = cJSON_GetObjectItemCaseSensitive(args, p.name);
        if (!v || cJSON_IsNull(v)) { if (p.req) return vfail(field, fc, msg, mc, p.name, "缺少必填参数"); continue; }
        switch (p.type) {
        case 'i': case 'n':
            if (!cJSON_IsNumber(v) || v->valuedouble != (double)(long)v->valuedouble) return vfail(field, fc, msg, mc, p.name, "需要整数");
            if (p.type == 'i' && range(p.spec, &lo, &hi) && (v->valuedouble < lo || v->valuedouble > hi)) { char m[48]; snprintf(m, sizeof m, "范围 %ld..%ld", lo, hi); return vfail(field, fc, msg, mc, p.name, m); }
            if (p.type == 'n') { char nb[16]; snprintf(nb, sizeof nb, "%ld", (long)v->valuedouble); if (!enum_has(p.spec, nb)) return vfail(field, fc, msg, mc, p.name, "取值不在允许范围"); }
            break;
        case 'b': if (!cJSON_IsBool(v)) return vfail(field, fc, msg, mc, p.name, "需要 true/false"); break;
        case 'k':
            if (cJSON_IsNumber(v)) { if (v->valuedouble != (double)(long)v->valuedouble || v->valuedouble < 0) return vfail(field, fc, msg, mc, p.name, "id 不合法"); break; }
            if (!cJSON_IsString(v) || !v->valuestring[0] || strlen(v->valuestring) > 16 || !u8ok(v->valuestring)) return vfail(field, fc, msg, mc, p.name, "id 不合法");
            break;
        case 'e': if (!cJSON_IsString(v) || !enum_has(p.spec, v->valuestring)) return vfail(field, fc, msg, mc, p.name, "取值不在允许范围"); break;
        case 't': if (!cJSON_IsString(v) || !is_hhmm(v->valuestring)) return vfail(field, fc, msg, mc, p.name, "格式 HH:MM"); break;
        case 'd': if (!cJSON_IsString(v) || !is_date(v->valuestring)) return vfail(field, fc, msg, mc, p.name, "格式 YYYY-MM-DD"); break;
        default:
            if (!cJSON_IsString(v) || !u8ok(v->valuestring)) return vfail(field, fc, msg, mc, p.name, "需要文字");
            if (range(p.spec, &lo, &hi)) { size_t n = u8count(v->valuestring); if ((long)n < lo || (long)n > hi) { char m[48]; snprintf(m, sizeof m, "%ld..%ld 字", lo, hi); return vfail(field, fc, msg, mc, p.name, m); } }
            break;
        }
    }
    return true;
}
bool ktools_needs_confirm(const ktool_def_t *t, const cJSON *args)
{
    if (t->flags & KTF_CONFIRM) return true;
    if (t->flags & KTF_CONFIRM_OFF) return cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(args, "on"));
    return false;
}

/* ---------- 执行与确认 ---------- */
static kt_host_t H;
static bool s_enabled = true;
static struct { bool on; char id[12]; const ktool_def_t *t; cJSON *args; kt_caller_t by; int64_t exp; } P;
static uint32_t s_seq;
void ktools_init(const kt_host_t *h) { if (h) H = *h; else memset(&H, 0, sizeof H); if (P.on) { cJSON_Delete(P.args); } memset(&P, 0, sizeof P); }
void ktools_set_enabled(bool on) { s_enabled = on; }
bool ktools_enabled(void) { return s_enabled; }
static int64_t now_s(void) { return H.now ? H.now() : 0; }

static char *errjson(const char *code, const char *msg, const char *field)
{
    cJSON *o = cJSON_CreateObject(); cJSON_AddFalseToObject(o, "ok"); cJSON_AddStringToObject(o, "error", code);
    if (msg) cJSON_AddStringToObject(o, "message", msg); if (field && *field) cJSON_AddStringToObject(o, "field", field);
    char *s = cJSON_PrintUnformatted(o); cJSON_Delete(o); return s;
}
static char *run(const ktool_def_t *t, const cJSON *args, kt_caller_t by, bool *ok_out)
{
    cJSON *out = cJSON_CreateObject();
    bool ok = H.exec ? H.exec(t, args, out, by) : false;
    if (!H.exec) { cJSON_AddStringToObject(out, "error", "unavailable"); }
    if (!cJSON_GetObjectItem(out, "ok")) cJSON_AddBoolToObject(out, "ok", ok);
    else ok = cJSON_IsTrue(cJSON_GetObjectItem(out, "ok"));
    char *s = cJSON_PrintUnformatted(out);
    if (s && strlen(s) > KTOOLS_RESULT_MAX) {   /* 结果过大：保留 ok 与 error，标 truncated */
        cJSON *r = cJSON_CreateObject(); cJSON_AddBoolToObject(r, "ok", ok); cJSON_AddTrueToObject(r, "truncated");
        cJSON *e = cJSON_GetObjectItem(out, "error"); if (cJSON_IsString(e)) cJSON_AddStringToObject(r, "error", e->valuestring);
        cJSON *c = cJSON_GetObjectItem(out, "count"); if (cJSON_IsNumber(c)) cJSON_AddNumberToObject(r, "count", c->valuedouble);
        free(s); s = cJSON_PrintUnformatted(r); cJSON_Delete(r);
    }
    if (H.event) { const cJSON *e = cJSON_GetObjectItem(out, "error"); H.event(t->name, by, ok, cJSON_IsString(e) ? e->valuestring : NULL); }
    cJSON_Delete(out);
    if (ok_out) *ok_out = ok;
    return s;
}

static void arg_str(const cJSON *a, const char *k, char *o, size_t cap)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(a, k);
    if (cJSON_IsString(v)) snprintf(o, cap, "%s", v->valuestring); else if (cJSON_IsNumber(v)) snprintf(o, cap, "%ld", (long)v->valuedouble); else o[0] = 0;
}
void ktools_confirm_text(const ktool_def_t *t, const cJSON *args, kt_caller_t by, char *out, size_t cap)
{
    const char *who = by == KT_BY_APP ? "手机 App" : "AI";
    if (!strcmp(t->name, "dev_open_page")) {
        const char *label = ktools_dev_page_label(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(args, "page")));
        snprintf(out, cap, "手机 App 请求打开「%s」，确认吗？", label ? label : "应用");
        return;
    }
    char id[24]; arg_str(args, "id", id, sizeof id);
    const char *what = !strcmp(t->name, "alarm_delete") ? "删除闹钟" : !strcmp(t->name, "note_delete") ? "删除便签" : !strcmp(t->name, "event_delete") ? "删除日程" :
                       !strcmp(t->name, "set_wifi") ? "关闭 Wi-Fi（会断开 AI 与手机连接）" : t->desc;
    if (id[0]) snprintf(out, cap, "%s 请求%s（编号 %s），确认吗？", who, what, id);
    else snprintf(out, cap, "%s 请求%s，确认吗？", who, what);
}

kt_status_t ktools_call(kt_caller_t by, const char *name, const char *args_json, char **result, char *id_out)
{
    *result = NULL; if (id_out) id_out[0] = 0;
    const ktool_def_t *t = ktools_find(name);
    if (!t) { *result = errjson("unknown_tool", "没有这个工具", NULL); return KT_E_UNKNOWN; }
    if (by != KT_BY_APP && !s_enabled) { *result = errjson("tools_off", "AI 工具已在设置里关闭", NULL); return KT_E_OFF; }
    if ((by == KT_BY_APP && !ktools_app_allowed(t)) || (by != KT_BY_APP && !ktools_ai_visible(t))) { *result = errjson("forbidden", "这个工具不对该调用方开放", NULL); return KT_E_FORBIDDEN; }
    cJSON *args = args_json && *args_json ? cJSON_Parse(args_json) : cJSON_CreateObject();
    if (!args) { *result = errjson("bad_args", "参数不是合法 JSON", "args"); return KT_E_ARGS; }
    char f[24], m[64];
    if (!ktools_validate(t, args, f, sizeof f, m, sizeof m)) { cJSON_Delete(args); *result = errjson("bad_args", m, f); return KT_E_ARGS; }
    if (ktools_needs_confirm(t, args)) {
        if (P.on) { cJSON_Delete(args); *result = errjson("busy", "已有一个操作在等待确认", NULL); return KT_E_BUSY; }
        P.on = true; P.t = t; P.args = args; P.by = by; P.exp = now_s() + KTOOLS_CONFIRM_SEC;
        snprintf(P.id, sizeof P.id, "k%07x", (unsigned)(++s_seq * 2654435761u >> 4) & 0xfffffff);
        char txt[160]; ktools_confirm_text(t, args, by, txt, sizeof txt);
        if (H.confirm) H.confirm(P.id, txt);
        cJSON *o = cJSON_CreateObject(); cJSON_AddFalseToObject(o, "ok"); cJSON_AddStringToObject(o, "status", "awaiting_confirm");
        cJSON_AddStringToObject(o, "id", P.id);
        cJSON_AddStringToObject(o, "message", "已请用户在 Kobi 屏幕上确认，尚未执行；不要告诉用户已经完成");
        *result = cJSON_PrintUnformatted(o); cJSON_Delete(o);
        if (id_out) snprintf(id_out, 12, "%s", P.id);
        return KT_AWAIT;
    }
    *result = run(t, args, by, NULL);
    cJSON_Delete(args);
    return KT_OK;
}

static void pend_clear(void) { cJSON_Delete(P.args); memset(&P, 0, sizeof P); if (H.confirm) H.confirm(NULL, NULL); }
bool ktools_confirm(const char *id, bool yes)
{
    if (!P.on || !id || strcmp(id, P.id)) return false;
    char pid[12]; snprintf(pid, sizeof pid, "%s", P.id);
    const ktool_def_t *t = P.t; cJSON *args = P.args; kt_caller_t by = P.by;
    P.args = NULL; P.on = false;   /* 先出队：执行器里再调工具不会被判 busy */
    if (H.confirm) H.confirm(NULL, NULL);
    char *r;
    int st;
    if (yes) { bool ok; r = run(t, args, by, &ok); st = ok ? 0 : 1; }
    else { r = errjson("cancelled", "用户在 Kobi 上取消了", NULL); st = 2; if (H.event) H.event(t->name, by, false, "cancelled"); }
    if (H.done) H.done(pid, st, r);
    free(r); cJSON_Delete(args); memset(&P, 0, sizeof P);
    return true;
}
const char *ktools_pending_id(void) { return P.on ? P.id : NULL; }
void ktools_tick(void)
{
    if (!P.on || now_s() < P.exp) return;
    char pid[12]; snprintf(pid, sizeof pid, "%s", P.id);
    const char *nm = P.t->name; kt_caller_t by = P.by;
    pend_clear();
    if (H.event) H.event(nm, by, false, "expired");
    if (H.done) { char *r = errjson("expired", "60 秒内没有确认，已取消", NULL); H.done(pid, 3, r); free(r); }
}

/* ---------- 降级 ---------- */
char *ktools_fallback_prompt(void)
{
    size_t cap = 6144, n = 0; char *s = (char *)malloc(cap); if (!s) return NULL;
    n += snprintf(s + n, cap - n, "\n\n你可以操作 Kobi 上的应用。需要时，单独输出一行：<<tool 工具名 {JSON参数}>>，然后停止输出，等待工具结果（会以「[工具结果]」开头发给你）再继续回答；不需要工具时正常回答，不要提这个格式。可用工具：\n");
    kp_param_t p;
    for (int i = 0; i < NT && n + 256 < cap; i++) {
        if (!ktools_ai_visible(&T[i])) continue;
        n += snprintf(s + n, cap - n, "- %s：%s", T[i].name, T[i].desc);
        bool first = true;
        for (int j = 0; param_at(T[i].params, j, &p); j++) { n += snprintf(s + n, cap - n, "%s%s%s", first ? " 参数 " : ", ", p.name, p.req ? "" : "?"); first = false; if (n + 64 > cap) break; }
        n += snprintf(s + n, cap - n, "\n");
    }
    return s;
}
bool ktools_fallback_parse(const char *text, char *name, size_t ncap, char **args, size_t *start, size_t *end)
{
    *args = NULL; if (!text) return false;
    const char *p = text;
    while ((p = strstr(p, "<<tool ")) != NULL) {
        const char *ls = p; while (ls > text && ls[-1] != '\n') ls--;
        const char *close = strstr(p, ">>"); const char *nl = strchr(p, '\n');
        if (!close || (nl && nl < close)) { p += 7; continue; }
        const char *q = p + 7; while (*q == ' ') q++;
        const char *ne = q; while (*ne && *ne != ' ' && *ne != '>' && *ne != '{') ne++;
        size_t nl2 = (size_t)(ne - q);
        if (!nl2 || nl2 >= ncap) { p = close; continue; }
        char nm[40]; if (nl2 >= sizeof nm) { p = close; continue; } memcpy(nm, q, nl2); nm[nl2] = 0;
        if (!ktools_ai_visible(ktools_find(nm))) { p = close; continue; }
        const char *js = ne; while (*js == ' ') js++;
        char *a;
        if (js == close) a = strdup("{}");
        else { size_t al = (size_t)(close - js); a = (char *)malloc(al + 1); if (!a) return false; memcpy(a, js, al); a[al] = 0; while (al && a[al - 1] == ' ') a[--al] = 0;
            cJSON *chk = cJSON_Parse(a); bool ok = cJSON_IsObject(chk); cJSON_Delete(chk); if (!ok) { free(a); p = close; continue; } }
        snprintf(name, ncap, "%s", nm); *args = a;
        const char *le = close + 2; if (*le == '\n') le++;
        if (start) *start = (size_t)(ls - text); if (end) *end = (size_t)(le - text);
        return true;
    }
    return false;
}
