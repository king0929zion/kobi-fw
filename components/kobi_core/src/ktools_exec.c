/* Kobi OS r4.2：工具执行器（数据类）。闹钟/便签/日程/设置/Wi-Fi/天气通过 kapi 内部请求执行 ——
 * 与手机 App 改数据走同一条校验、版本、事件与「页面重新加载」路径，所以执行后界面自动同步。
 * 计时器、番茄钟、打开页面、画板/语音备忘概况由宿主（kobi_ui/tools_host.c）实现，温湿度读 kenv，气泡交给 kbub。 */
#include "ktools.h"
#include "kobi_deco_catalog.h"
#include "kapi.h"
#include "kobi_calc.h"
#include "kenv.h"
#include "kbub.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static kt_ui_fn s_ui;
void ktools_exec_set_ui(kt_ui_fn f) { s_ui = f; }

static const char *gs(const cJSON *o, const char *k) { const cJSON *x = cJSON_GetObjectItemCaseSensitive(o, k); return cJSON_IsString(x) ? x->valuestring : NULL; }
static void idarg(const cJSON *a, char *o, size_t cap)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(a, "id");
    if (cJSON_IsString(v)) snprintf(o, cap, "%s", v->valuestring); else if (cJSON_IsNumber(v)) snprintf(o, cap, "%ld", (long)v->valuedouble); else o[0] = 0;
    for (char *p = o; *p; p++) if (*p == '/' || *p == '?' || *p == '%') *p = '_';   /* 不让 id 改写路径 */
}
/* 内部请求；把 kapi 的错误体转成工具结果的 error/message */
static int call(const char *m, const char *path, const char *q, cJSON *body, cJSON **resp, cJSON *out)
{
    char *b = body ? cJSON_PrintUnformatted(body) : NULL;
    int st = kapi_internal(m, path, q, b, resp);
    free(b);
    if (st >= 300 && out) {
        const cJSON *e = cJSON_GetObjectItem(resp ? *resp : NULL, "error");
        const char *code = gs(e, "code"), *msg = gs(e, "message"), *f = gs(e, "field");
        cJSON_AddFalseToObject(out, "ok");
        cJSON_AddStringToObject(out, "error", code ? code : "failed");
        if (msg) cJSON_AddStringToObject(out, "message", msg);
        if (f) cJSON_AddStringToObject(out, "field", f);
    }
    return st;
}
static bool fail(cJSON *out, const char *code, const char *msg) { cJSON_AddFalseToObject(out, "ok"); cJSON_AddStringToObject(out, "error", code); if (msg) cJSON_AddStringToObject(out, "message", msg); return false; }
static void clip(cJSON *o, const char *k, const char *s, int maxch)
{
    char buf[400]; int n = 0, ch = 0; const char *p = s ? s : "";
    while (*p && n < (int)sizeof buf - 8) { int l = ((unsigned char)*p & 0x80) == 0 ? 1 : ((unsigned char)*p & 0xE0) == 0xC0 ? 2 : ((unsigned char)*p & 0xF0) == 0xE0 ? 3 : 4;
        if (ch >= maxch) { memcpy(buf + n, "…", 3); n += 3; break; } if (*p == '\n') { buf[n++] = ' '; p++; ch++; continue; }
        for (int i = 0; i < l && *p; i++) buf[n++] = *p++; ch++; }
    buf[n] = 0; cJSON_AddStringToObject(o, k, buf);
}
static bool settings_patch(const char *grp, const char *key, cJSON *val, cJSON *out)
{
    cJSON *b = cJSON_CreateObject(), *g = cJSON_AddObjectToObject(b, grp); cJSON_AddItemToObject(g, key, val);
    cJSON *r = NULL; int st = call("PATCH", "/api/v1/settings", NULL, b, &r, out);
    cJSON_Delete(b); cJSON_Delete(r);
    if (st == 200) { cJSON_AddTrueToObject(out, "ok"); return true; }
    return false;
}
/* 模型常写 ASCII 记法：sqrt / pi / asin / log10 → 计算器自己的记法（√ π sin⁻¹ lg） */
static void calc_norm(const char *in, char *o, size_t cap)
{
    static const char *const A[][2] = {{"asin", "sin⁻¹"}, {"acos", "cos⁻¹"}, {"atan", "tan⁻¹"}, {"sqrt", "√"}, {"log10", "lg"}, {"pi", "π"}, {"PI", "π"}, {"**", "^"}};
    size_t n = 0;
    while (*in && n + 8 < cap) {
        bool hit = false;
        for (unsigned i = 0; i < sizeof A / sizeof A[0]; i++) { size_t l = strlen(A[i][0]); if (!strncmp(in, A[i][0], l)) { size_t k = strlen(A[i][1]); if (n + k >= cap) break; memcpy(o + n, A[i][1], k); n += k; in += l; hit = true; break; } }
        if (!hit) { if (*in != ' ') o[n++] = *in; in++; }
    }
    o[n] = 0;
}
#define DECO_ID(id, zh, en) #id,
static const char *const DECO[] = { KOBI_DECO_CATALOG(DECO_ID) };
#undef DECO_ID

bool ktools_exec_default(const ktool_def_t *t, const cJSON *a, cJSON *out, kt_caller_t by)
{
    (void)by;
    const char *n = t->name; char id[24], path[64]; cJSON *r = NULL; int st;
    /* ---------- 闹钟 ---------- */
    if (!strcmp(n, "alarm_list")) {
        if ((st = call("GET", "/api/v1/alarms", NULL, NULL, &r, out)) != 200) { cJSON_Delete(r); return false; }
        cJSON *it, *arr = cJSON_AddArrayToObject(out, "alarms"); int c = 0;
        cJSON_ArrayForEach(it, cJSON_GetObjectItem(r, "items")) {
            cJSON *x = cJSON_CreateObject(); cJSON_AddItemToObject(x, "id", cJSON_Duplicate(cJSON_GetObjectItem(it, "id"), false));
            cJSON_AddStringToObject(x, "time", gs(it, "time") ? gs(it, "time") : ""); cJSON_AddStringToObject(x, "label", gs(it, "label") ? gs(it, "label") : "");
            cJSON_AddStringToObject(x, "repeat", gs(it, "repeat") ? gs(it, "repeat") : "once");
            cJSON_AddBoolToObject(x, "on", cJSON_IsTrue(cJSON_GetObjectItem(it, "enabled")));
            cJSON_AddItemToObject(x, "nextAt", cJSON_Duplicate(cJSON_GetObjectItem(it, "nextAt"), false));
            cJSON_AddItemToArray(arr, x); c++;
        }
        cJSON_AddNumberToObject(out, "count", c); cJSON_Delete(r); cJSON_AddTrueToObject(out, "ok"); return true;
    }
    if (!strcmp(n, "alarm_add")) {
        cJSON *b = cJSON_CreateObject(); cJSON_AddStringToObject(b, "time", gs(a, "time"));
        if (gs(a, "label")) cJSON_AddStringToObject(b, "label", gs(a, "label"));
        cJSON_AddStringToObject(b, "repeat", gs(a, "repeat") ? gs(a, "repeat") : "once"); cJSON_AddTrueToObject(b, "enabled");
        st = call("POST", "/api/v1/alarms", NULL, b, &r, out); cJSON_Delete(b);
        if (st == 201) { cJSON_AddTrueToObject(out, "ok"); cJSON_AddItemToObject(out, "id", cJSON_Duplicate(cJSON_GetObjectItem(r, "id"), false)); cJSON_AddItemToObject(out, "nextAt", cJSON_Duplicate(cJSON_GetObjectItem(r, "nextAt"), false)); }
        cJSON_Delete(r); return st == 201;
    }
    if (!strcmp(n, "alarm_set_enabled") || !strcmp(n, "alarm_delete")) {
        idarg(a, id, sizeof id); snprintf(path, sizeof path, "/api/v1/alarms/%s", id);
        bool del = !strcmp(n, "alarm_delete"); cJSON *b = NULL;
        if (!del) { b = cJSON_CreateObject(); cJSON_AddBoolToObject(b, "enabled", cJSON_IsTrue(cJSON_GetObjectItem(a, "on"))); }
        st = call(del ? "DELETE" : "PATCH", path, NULL, b, &r, out); cJSON_Delete(b); cJSON_Delete(r);
        if (st == 200) cJSON_AddTrueToObject(out, "ok"); return st == 200;
    }
    if (!strcmp(n, "alarm_stop")) { st = call("POST", "/api/v1/alarms/stop", NULL, NULL, &r, out); if (st == 200) { cJSON_AddTrueToObject(out, "ok"); cJSON_AddItemToObject(out, "stopped", cJSON_Duplicate(cJSON_GetObjectItem(r, "stopped"), false)); } cJSON_Delete(r); return st == 200; }
    /* ---------- 天气 ---------- */
    if (!strcmp(n, "weather_get")) {
        if ((st = call("GET", "/api/v1/weather", NULL, NULL, &r, out)) != 200) { cJSON_Delete(r); return false; }
        if (!cJSON_GetObjectItem(r, "now") && !cJSON_GetObjectItem(r, "current")) { cJSON_Delete(r); return fail(out, "no_data", "还没有天气数据，可以先刷新"); }
        cJSON *it; cJSON_ArrayForEach(it, r) if (strcmp(it->string, "hours")) cJSON_AddItemToObject(out, it->string, cJSON_Duplicate(it, true));   /* 逐小时太长，不回填 */
        cJSON_Delete(r); cJSON_AddTrueToObject(out, "ok"); return true;
    }
    if (!strcmp(n, "weather_refresh")) { st = call("POST", "/api/v1/weather/refresh", NULL, NULL, &r, out); cJSON_Delete(r); if (st == 202) cJSON_AddTrueToObject(out, "ok"); return st == 202; }
    /* ---------- 便签 ---------- */
    if (!strcmp(n, "note_list")) {
        if ((st = call("GET", "/api/v1/notes", NULL, NULL, &r, out)) != 200) { cJSON_Delete(r); return false; }
        const char *q = gs(a, "query"); const cJSON *lm = cJSON_GetObjectItem(a, "limit"); int lim = cJSON_IsNumber(lm) ? lm->valueint : 10, c = 0, tot = 0;
        cJSON *it, *arr = cJSON_AddArrayToObject(out, "notes");
        cJSON_ArrayForEach(it, cJSON_GetObjectItem(r, "items")) {
            const char *tx = gs(it, "text"); if (q && *q && (!tx || !strstr(tx, q))) continue;
            tot++; if (c >= lim) continue;
            cJSON *x = cJSON_CreateObject(); cJSON_AddItemToObject(x, "id", cJSON_Duplicate(cJSON_GetObjectItem(it, "id"), false));
            clip(x, "title", gs(it, "title"), 20); clip(x, "summary", tx, 40); cJSON_AddBoolToObject(x, "pinned", cJSON_IsTrue(cJSON_GetObjectItem(it, "pinned")));
            cJSON_AddItemToArray(arr, x); c++;
        }
        cJSON_AddNumberToObject(out, "count", tot); cJSON_Delete(r); cJSON_AddTrueToObject(out, "ok"); return true;
    }
    if (!strcmp(n, "note_get")) {
        idarg(a, id, sizeof id); snprintf(path, sizeof path, "/api/v1/notes/%s", id);
        if ((st = call("GET", path, NULL, NULL, &r, out)) != 200) { cJSON_Delete(r); return false; }
        cJSON_AddItemToObject(out, "id", cJSON_Duplicate(cJSON_GetObjectItem(r, "id"), false)); clip(out, "text", gs(r, "text"), 300);
        cJSON_AddBoolToObject(out, "pinned", cJSON_IsTrue(cJSON_GetObjectItem(r, "pinned"))); cJSON_Delete(r); cJSON_AddTrueToObject(out, "ok"); return true;
    }
    if (!strcmp(n, "note_add")) {
        cJSON *b = cJSON_CreateObject(); cJSON_AddStringToObject(b, "text", gs(a, "text"));
        if (cJSON_IsTrue(cJSON_GetObjectItem(a, "pinned"))) cJSON_AddTrueToObject(b, "pinned");
        st = call("POST", "/api/v1/notes", NULL, b, &r, out); cJSON_Delete(b);
        if (st == 201) { cJSON_AddTrueToObject(out, "ok"); cJSON_AddItemToObject(out, "id", cJSON_Duplicate(cJSON_GetObjectItem(r, "id"), false)); }
        cJSON_Delete(r); return st == 201;
    }
    if (!strcmp(n, "note_append") || !strcmp(n, "note_pin") || !strcmp(n, "note_delete")) {
        idarg(a, id, sizeof id); snprintf(path, sizeof path, "/api/v1/notes/%s", id);
        if (!strcmp(n, "note_delete")) { st = call("DELETE", path, NULL, NULL, &r, out); cJSON_Delete(r); if (st == 200) cJSON_AddTrueToObject(out, "ok"); return st == 200; }
        cJSON *b = cJSON_CreateObject();
        if (!strcmp(n, "note_pin")) cJSON_AddBoolToObject(b, "pinned", cJSON_IsTrue(cJSON_GetObjectItem(a, "on")));
        else {
            if ((st = call("GET", path, NULL, NULL, &r, out)) != 200) { cJSON_Delete(r); cJSON_Delete(b); return false; }
            cJSON *bl = cJSON_Duplicate(cJSON_GetObjectItem(r, "blocks"), true); if (!bl) bl = cJSON_CreateArray();
            if (cJSON_GetArraySize(bl) >= 24) { cJSON_Delete(bl); cJSON_Delete(r); cJSON_Delete(b); return fail(out, "full", "这条便签已经有 24 段，放不下了"); }
            cJSON *y = cJSON_CreateObject(); bool chk = cJSON_IsTrue(cJSON_GetObjectItem(a, "check"));
            cJSON_AddStringToObject(y, "t", chk ? "check" : "text"); cJSON_AddStringToObject(y, "v", gs(a, "text")); if (chk) cJSON_AddFalseToObject(y, "c");
            cJSON_AddItemToArray(bl, y);
            cJSON_AddStringToObject(b, "title", gs(r, "title") ? gs(r, "title") : ""); cJSON_AddItemToObject(b, "blocks", bl);
            cJSON_Delete(r); r = NULL;
        }
        st = call("PATCH", path, NULL, b, &r, out); cJSON_Delete(b); cJSON_Delete(r);
        if (st == 200) cJSON_AddTrueToObject(out, "ok"); return st == 200;
    }
    /* ---------- 日历 ---------- */
    if (!strcmp(n, "event_list")) {
        if ((st = call("GET", "/api/v1/calendar", NULL, NULL, &r, out)) != 200) { cJSON_Delete(r); return false; }
        char from[12]; const char *f = gs(a, "from");
        if (f) snprintf(from, sizeof from, "%s", f); else { time_t now = (time_t)kapi_now(); struct tm tm; localtime_r(&now, &tm); strftime(from, sizeof from, "%Y-%m-%d", &tm); }
        const cJSON *dv = cJSON_GetObjectItem(a, "days"); int days = cJSON_IsNumber(dv) ? dv->valueint : 7;
        struct tm t0 = {0}; t0.tm_year = atoi(from) - 1900; t0.tm_mon = atoi(from + 5) - 1; t0.tm_mday = atoi(from + 8) + days; t0.tm_hour = 12; t0.tm_isdst = -1; mktime(&t0);
        char to[12]; strftime(to, sizeof to, "%Y-%m-%d", &t0);
        cJSON *it, *arr = cJSON_AddArrayToObject(out, "events"); int c = 0;
        cJSON_ArrayForEach(it, cJSON_GetObjectItem(r, "items")) {
            const char *d = gs(it, "date"), *rp = gs(it, "repeat"); if (!d) continue;
            bool rep = rp && strcmp(rp, "none");
            if (!rep && (strcmp(d, from) < 0 || strcmp(d, to) >= 0)) continue;
            if (rep && strcmp(d, to) >= 0) continue;
            if (c >= 20) { c++; continue; }
            cJSON *x = cJSON_CreateObject(); cJSON_AddItemToObject(x, "id", cJSON_Duplicate(cJSON_GetObjectItem(it, "id"), false));
            clip(x, "title", gs(it, "title"), 40); cJSON_AddStringToObject(x, "date", d); cJSON_AddStringToObject(x, "time", gs(it, "time") ? gs(it, "time") : "");
            cJSON_AddStringToObject(x, "repeat", rp ? rp : "none"); cJSON_AddItemToObject(x, "remind", cJSON_Duplicate(cJSON_GetObjectItem(it, "remind"), false));
            cJSON_AddItemToArray(arr, x); c++;
        }
        cJSON_AddNumberToObject(out, "count", c); cJSON_AddStringToObject(out, "from", from); cJSON_AddStringToObject(out, "to", to);
        cJSON_Delete(r); cJSON_AddTrueToObject(out, "ok"); return true;
    }
    if (!strcmp(n, "event_add")) {
        cJSON *b = cJSON_Duplicate(a, true);
        st = call("POST", "/api/v1/calendar", NULL, b, &r, out); cJSON_Delete(b);
        if (st == 201) { cJSON_AddTrueToObject(out, "ok"); cJSON_AddItemToObject(out, "id", cJSON_Duplicate(cJSON_GetObjectItem(r, "id"), false)); }
        cJSON_Delete(r); return st == 201;
    }
    if (!strcmp(n, "event_delete")) { idarg(a, id, sizeof id); snprintf(path, sizeof path, "/api/v1/calendar/%s", id); st = call("DELETE", path, NULL, NULL, &r, out); cJSON_Delete(r); if (st == 200) cJSON_AddTrueToObject(out, "ok"); return st == 200; }
    /* ---------- 计算器 ---------- */
    if (!strcmp(n, "calc_eval")) {
        calc_val_t v, ans; memset(&ans, 0, sizeof ans);
        char ex0[256]; calc_norm(gs(a, "expr"), ex0, sizeof ex0);
        if (!calc_eval_x(ex0, true, &ans, &v)) return fail(out, "error", "表达式有误");
        char ex[64], dec[48]; calc_present(&v, false, ex, sizeof ex, dec, sizeof dec);
        cJSON_AddTrueToObject(out, "ok"); cJSON_AddStringToObject(out, "exact", ex); cJSON_AddStringToObject(out, "decimal", dec); return true;
    }
    /* ---------- 控制中心 ---------- */
    if (!strcmp(n, "device_status")) {
        if ((st = call("GET", "/api/v1/settings", NULL, NULL, &r, out)) != 200) { cJSON_Delete(r); return false; }
        cJSON *s = cJSON_GetObjectItem(r, "settings"), *d = cJSON_GetObjectItem(s, "display"), *nt = cJSON_GetObjectItem(s, "notify");
        cJSON_AddItemToObject(out, "volume", cJSON_Duplicate(cJSON_GetObjectItem(d, "volume"), false));
        cJSON_AddItemToObject(out, "brightness", cJSON_Duplicate(cJSON_GetObjectItem(d, "brightness"), false));
        cJSON_AddItemToObject(out, "theme", cJSON_Duplicate(cJSON_GetObjectItem(d, "theme"), false));
        cJSON_AddItemToObject(out, "dnd", cJSON_Duplicate(cJSON_GetObjectItem(nt, "dnd"), false));
        cJSON_Delete(r); r = NULL;
        if (call("GET", "/api/v1/wifi", NULL, NULL, &r, NULL) == 200) { cJSON_AddItemToObject(out, "wifiOn", cJSON_Duplicate(cJSON_GetObjectItem(r, "on"), false)); cJSON_AddItemToObject(out, "wifiConnected", cJSON_Duplicate(cJSON_GetObjectItem(r, "connected"), false)); }
        cJSON_Delete(r); cJSON_AddNullToObject(out, "battery"); cJSON_AddTrueToObject(out, "ok"); return true;
    }
    if (!strcmp(n, "set_volume")) { bool ok = settings_patch("display", "volume", cJSON_CreateNumber(cJSON_GetObjectItem(a, "level")->valueint), out); if (ok) cJSON_AddNumberToObject(out, "volume", cJSON_GetObjectItem(a, "level")->valueint); return ok; }
    if (!strcmp(n, "set_brightness")) { bool ok = settings_patch("display", "brightness", cJSON_CreateNumber(cJSON_GetObjectItem(a, "level")->valueint), out); if (ok) cJSON_AddNumberToObject(out, "brightness", cJSON_GetObjectItem(a, "level")->valueint); return ok; }
    if (!strcmp(n, "set_theme")) return settings_patch("display", "theme", cJSON_CreateString(gs(a, "mode")), out);
    if (!strcmp(n, "set_dnd")) return settings_patch("notify", "dnd", cJSON_CreateBool(cJSON_IsTrue(cJSON_GetObjectItem(a, "on"))), out);
    if (!strcmp(n, "set_decoration")) {
        const char *name = gs(a, "name");
        for (int i = 0; name && i <= KOBI_DECO_N; i++)
            if (!strcmp(DECO[i], name)) return settings_patch("kobi", "deco", cJSON_CreateNumber(i), out);
        return fail(out, "bad_value", "未知装饰");
    }
    if (!strcmp(n, "set_wifi")) {
        cJSON *b = cJSON_CreateObject(); cJSON_AddBoolToObject(b, "on", cJSON_IsTrue(cJSON_GetObjectItem(a, "on")));
        st = call("PATCH", "/api/v1/wifi", NULL, b, &r, out); cJSON_Delete(b); cJSON_Delete(r); if (st == 200) cJSON_AddTrueToObject(out, "ok"); return st == 200;
    }
    /* ---------- 温湿度 / 气泡 ---------- */
    if (!strcmp(n, "env_get")) {
        cJSON *e = kenv_json(); bool ok = e && cJSON_IsTrue(cJSON_GetObjectItem(e, "present"));
        cJSON *it; cJSON_ArrayForEach(it, e) cJSON_AddItemToObject(out, it->string, cJSON_Duplicate(it, true));
        cJSON_Delete(e);
        if (!ok) return fail(out, "sensor_missing", "没有检测到温湿度传感器");
        cJSON_AddTrueToObject(out, "ok"); return true;
    }
    if (!strcmp(n, "kobi_bubble")) {
        char why[16] = ""; bool shown = kbub_post(KB_SRC_AI, gs(a, "text"), 8, false, NULL, why, sizeof why) != NULL && !why[0];
        cJSON_AddTrueToObject(out, "ok"); cJSON_AddBoolToObject(out, "shown", shown);
        if (why[0]) cJSON_AddStringToObject(out, "reason", why); return true;
    }
    /* ---------- 宿主（界面状态）---------- */
    if (s_ui) return s_ui(n, a, out);
    return fail(out, "unavailable", "这个工具在当前环境不可用");
}
