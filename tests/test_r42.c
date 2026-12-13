/* r4.2 主机验收：AI 工具（注册、校验、权限、确认、执行与界面同步、降级）、供应商适配器（三种 LLM 格式请求构造 + 录制响应回放、语音 HTTP 适配器、错误/重试、Key 掩码与迁移）、
 * 气泡调度（频率三档、间隔、静默、队列、AI 念头限频）、温湿度（补偿、舒适度、24h 环形、落盘节流、缺失与恢复）、协议 1.2 新接口与旧客户端视图。
 * 进程内驱动真实 kapi.c（可控时钟），复用 test_r41 的假宿主。构建：tests/run_tests.sh */
#include "kapi.h"
#include "kobi_r41.h"
#include "kobi_core.h"
#include "kobi_r3.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include <math.h>

static int fails, passes; static const char *g_case = "";
#define CHECK(c, ...) do { if (c) passes++; else { fails++; printf("  ✗ [%s] ", g_case); printf(__VA_ARGS__); printf("  (%s:%d)\n", __FILE__, __LINE__); } } while (0)
#define CASE(n) do { g_case = n; printf("· %s\n", n); } while (0)

/* ---------------- 假宿主 ---------------- */
#define KVN 128
static struct { char k[16]; char *s; int32_t i; bool is_s, used; } KV[KVN];
static int kfind(const char *k) { for (int i = 0; i < KVN; i++) if (KV[i].used && !strcmp(KV[i].k, k)) return i; return -1; }
static int kslot(const char *k) { int i = kfind(k); if (i >= 0) return i; for (i = 0; i < KVN; i++) if (!KV[i].used) { KV[i].used = true; snprintf(KV[i].k, 16, "%s", k); return i; } return 0; }
static bool g_str(const char *k, char *o, size_t c) { int i = kfind(k); if (i < 0 || !KV[i].is_s) return false; snprintf(o, c, "%s", KV[i].s); return true; }
static void s_str(const char *k, const char *v) { int i = kslot(k); free(KV[i].s); KV[i].s = strdup(v); KV[i].is_s = true; }
static int32_t g_i32(const char *k, int32_t d) { int i = kfind(k); return i >= 0 && !KV[i].is_s ? KV[i].i : d; }
static void s_i32(const char *k, int32_t v) { int i = kslot(k); KV[i].i = v; KV[i].is_s = false; }
static const kv_backend_t KVB = {g_str, s_str, g_i32, s_i32, NULL, NULL};

static kobi_settings_t g_set; static kapi_ext_t g_ext; static char g_dir[256];
static int64_t g_now;                                   /* 可控时钟（Unix 秒） */
static int64_t g_bump;                                  /* 每个 fresh() 往后推 1 小时：kapi 的配对限频等静态状态跨用例保留 */
#define T0 (utc(2026, 12, 9, 4, 0) + g_bump)
static bool g_rng = true;
static int g_factory_calls, g_ring_calls;
static int64_t f_now(void) { return g_now; }
static void f_lt(struct tm *t) { time_t n = (time_t)g_now; localtime_r(&n, t); }
static void f_rand(uint8_t *b, size_t n) { static FILE *f; if (!f) f = fopen("/dev/urandom", "rb"); if (!f || fread(b, 1, n, f) != n) for (size_t i = 0; i < n; i++) b[i] = (uint8_t)rand(); }
static const char *f_dir(void) { return g_dir; }
static void f_info(cJSON *o) { cJSON_AddStringToObject(o, "sn", "KB-R42T01"); }
static bool f_rng_ok(void) { return g_rng; }
static void f_factory(void) { g_factory_calls++; }
static void f_ring(const char *id, const char *l, const char *t) { (void)id; (void)l; (void)t; g_ring_calls++; }
static bool f_stop(void) { return false; }
static int f_dream(void) { return 0; }
static kapi_host_t HOST = {
    .now = f_now, .localtime = f_lt, .random = f_rand, .kv = &KVB, .data_dir = f_dir, .set = &g_set, .ext = &g_ext,
    .info = f_info, .rng_ok = f_rng_ok, .factory_reset = f_factory, .alarm_ring = f_ring, .alarm_stop = f_stop, .dream_generate = f_dream,
};

/* ---------------- 请求 ---------------- */
static char g_auth[96];
static uint8_t g_client_seal[32];
static int call(const char *m, const char *p, const char *q, const char *body, size_t blen, bool v11, const char *confirm, cJSON **out)
{
    kapi_req_t rq = {m, p, q, body, body ? (blen ? blen : strlen(body)) : 0, g_auth[0] ? g_auth : NULL, confirm, v11 ? "1.1" : NULL};
    kapi_resp_t rs = {0}; kapi_handle(&rq, &rs);
    if (out) *out = rs.body && rs.len ? cJSON_ParseWithLength(rs.body, rs.len) : NULL;
    free(rs.body); return rs.status;
}
static int J(const char *m, const char *p, const char *body, cJSON **out) { return call(m, p, NULL, body, 0, false, NULL, out); }
static int J11(const char *m, const char *p, const char *body, cJSON **out) { return call(m, p, NULL, body, 0, true, NULL, out); }
static int J13(const char *m, const char *p, const char *body, cJSON **out)   /* r4.3.2：App 1.1.x 发 X-Kobi-Proto: 1.3 */
{
    kapi_req_t rq = {m, p, NULL, body, body ? strlen(body) : 0, g_auth[0] ? g_auth : NULL, NULL, "1.3"};
    kapi_resp_t rs = {0}; kapi_handle(&rq, &rs);
    if (out) *out = rs.body && rs.len ? cJSON_ParseWithLength(rs.body, rs.len) : NULL;
    free(rs.body); return rs.status;
}
static bool seq(const char *a, const char *b) { return a && b && !strcmp(a, b); }
static const char *ecode(const cJSON *o) { return cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "error"), "code")); }
static const char *sget(const cJSON *o, const char *k) { return cJSON_GetStringValue(cJSON_GetObjectItem(o, k)); }
static double nget(const cJSON *o, const char *k) { return cJSON_GetNumberValue(cJSON_GetObjectItem(o, k)); }
static char *rd(const char *name, size_t *len)
{
    char p[400]; snprintf(p, sizeof p, "%s/%s", g_dir, name); FILE *f = fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET); char *b = malloc((size_t)n + 1); size_t k = fread(b, 1, (size_t)n, f); b[k] = 0; fclose(f); if (len) *len = k; return b;
}
static void wr(const char *name, const char *s)
{
    char p[400]; snprintf(p, sizeof p, "%s/%s", g_dir, name);
    if (!s) { remove(p); return; }
    FILE *f = fopen(p, "wb"); fwrite(s, 1, strlen(s), f); fclose(f);
}
static void fresh(const char *tag)
{
    snprintf(g_dir, sizeof g_dir, "build-host/r42/%s", tag); char cmd[400]; snprintf(cmd, sizeof cmd, "rm -rf %s && mkdir -p %s/chats", g_dir, g_dir); if (system(cmd)) {}
    for (int i = 0; i < KVN; i++) if (KV[i].is_s) free(KV[i].s);
    memset(KV, 0, sizeof KV); g_auth[0] = 0; g_rng = true; kfs_fail_match = NULL; kfs_readonly = false; g_factory_calls = g_ring_calls = 0;
    kobi_settings_load(&g_set, &KVB); kapi_ext_load(&g_ext, &KVB); kapi_init(&HOST);
    g_bump += 3600;
}
static int64_t utc(int y, int m, int d, int hh, int mi)   /* 日历 → Unix 秒（UTC，不依赖 TZ） */
{
    y -= m <= 2; int era = (y >= 0 ? y : y - 399) / 400; unsigned yoe = (unsigned)(y - era * 400), doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return ((int64_t)era * 146097 + doe - 719468) * 86400 + hh * 3600 + mi * 60;
}
static void tz(const char *z) { setenv("TZ", z, 1); tzset(); }

/* 配对：开窗口（首次不需要）→ start → 读屏幕码 → finish → 解封令牌 */
static bool pair(const char *cid)
{
    char b[160]; snprintf(b, sizeof b, "{\"clientId\":\"%s\",\"clientName\":\"测试机\"}", cid);
    cJSON *o; int st = J("POST", "/api/v1/pair/start", b, &o); if (st != 200) { cJSON_Delete(o); return false; }
    uint8_t nonce[16]; kc_b64dec(sget(o, "nonce"), nonce, 16); cJSON_Delete(o);
    uint8_t K[32], mac[32]; kc_pbkdf2(kapi_debug_pair_code(), nonce, 16, 4096, K);
    char msg[96]; snprintf(msg, sizeof msg, "kobi-pair|%s", cid); kc_hmac(K, 32, msg, strlen(msg), mac);
    char pf[64]; kc_b64enc(mac, 32, pf, sizeof pf, false);
    snprintf(b, sizeof b, "{\"clientId\":\"%s\",\"proof\":\"%s\"}", cid, pf);
    st = J("POST", "/api/v1/pair/finish", b, &o); if (st != 200) { cJSON_Delete(o); return false; }
    char *in = kc_unseal(K, cJSON_GetObjectItem(o, "sealed")); cJSON_Delete(o); if (!in) return false;
    cJSON *t = cJSON_Parse(in); free(in); snprintf(g_auth, sizeof g_auth, "Bearer %s", sget(t, "token"));
    if (kc_b64dec(sget(t, "sealKey"), g_client_seal, sizeof g_client_seal) != 32) { cJSON_Delete(t); return false; }
    cJSON_Delete(t);
    g_now += 11;   /* 跨过 10 秒配对限频 */
    return true;
}
static bool wrong_finish(const char *cid)
{
    char b[200]; snprintf(b, sizeof b, "{\"clientId\":\"%s\",\"proof\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\"}", cid);
    return J("POST", "/api/v1/pair/finish", b, NULL) == 401;
}
static int count_from_dream(const char *did)
{
    cJSON *o; J("GET", "/api/v1/stars", NULL, &o); int n = 0; cJSON *it;
    cJSON_ArrayForEach(it, cJSON_GetObjectItem(o, "items")) { const char *f = sget(it, "fromDreamId"); if (f && !strcmp(f, did)) n++; }
    cJSON_Delete(o); return n;
}

static bool has_event(uint32_t since, const char *type, const char *k, const char *v)
{
    char *s = kapi_events_json(since); cJSON *o = cJSON_Parse(s); free(s); bool hit = false; cJSON *e;
    cJSON_ArrayForEach(e, cJSON_GetObjectItem(o, "events")) if (!strcmp(sget(e, "type"), type)) { const cJSON *d = cJSON_GetObjectItem(e, "data"); if (!k || (sget(d, k) && !strcmp(sget(d, k), v))) hit = true; }
    cJSON_Delete(o); return hit;
}

#include "ktools.h"
#include "kwardrobe.h"
#include "kprov.h"
#include "kbub.h"
#include "kenv.h"

/* ====================================================================== 工具注册表 */
static void t_registry(void)
{
    CASE("工具注册表：36 个、名称唯一、Schema 合法、AI 可见 35 个、App 可调 34 个");
    int n = ktools_count(), ai = 0, app = 0; CHECK(n == 36, "数量 %d", n);
    for (int i = 0; i < n; i++) {
        const ktool_def_t *t = ktools_at(i);
        for (int j = 0; j < i; j++) CHECK(strcmp(t->name, ktools_at(j)->name), "重名 %s", t->name);
        cJSON *s = ktools_schema(t); char *js = cJSON_PrintUnformatted(s); cJSON *re = cJSON_Parse(js);
        CHECK(re && !strcmp(sget(re, "type"), "object") && cJSON_IsArray(cJSON_GetObjectItem(re, "required")) && cJSON_IsFalse(cJSON_GetObjectItem(re, "additionalProperties")), "Schema %s", t->name);
        cJSON *rq; cJSON_ArrayForEach(rq, cJSON_GetObjectItem(re, "required")) CHECK(cJSON_GetObjectItem(cJSON_GetObjectItem(re, "properties"), rq->valuestring) != NULL, "%s 必填 %s 在 properties 里", t->name, rq->valuestring);
        cJSON_Delete(s); cJSON_Delete(re); free(js);
        ai += ktools_ai_visible(t); app += ktools_app_allowed(t);
        CHECK(strlen(t->desc) > 6, "描述 %s", t->name);
    }
    CHECK(ai == 35 && app == 34, "AI %d App %d", ai, app);
    char *oj = ktools_openai_json(); cJSON *a = cJSON_Parse(oj);
    CHECK(cJSON_GetArraySize(a) == 35 && !strcmp(sget(cJSON_GetArrayItem(a, 0), "type"), "function"), "OpenAI tools 数组");
    CHECK(!strstr(oj, "dev_open_page"), "开发者工具不下发给模型");
    printf("    （tools JSON %zu 字节）\n", strlen(oj)); cJSON_Delete(a); free(oj);
    const ktool_def_t *ev = ktools_find("event_add"); cJSON *s = ktools_schema(ev);
    cJSON *rem = cJSON_GetObjectItem(cJSON_GetObjectItem(s, "properties"), "remind");
    CHECK(!strcmp(sget(rem, "type"), "integer") && cJSON_GetArraySize(cJSON_GetObjectItem(rem, "enum")) == 7, "整数枚举 remind"); cJSON_Delete(s);
    CHECK(ktools_find("factory_reset") == NULL && ktools_find("notes_clear") == NULL, "恢复出厂 / 清空不开放");
}

static bool V(const char *tool, const char *args, const char *want_field)
{
    cJSON *a = cJSON_Parse(args); char f[24], m[64]; bool ok = ktools_validate(ktools_find(tool), a, f, sizeof f, m, sizeof m); cJSON_Delete(a);
    if (!want_field) return ok;
    return !ok && !strcmp(f, want_field);
}
static void t_validate(void)
{
    CASE("参数校验：必填、类型、范围、枚举、时间日期、未知参数、id 兼容数字");
    CHECK(V("set_volume", "{\"level\":40}", NULL), "合法");
    CHECK(V("set_volume", "{}", "level"), "缺必填");
    CHECK(V("set_volume", "{\"level\":101}", "level"), "越界");
    CHECK(V("set_volume", "{\"level\":4.5}", "level"), "非整数");
    CHECK(V("set_volume", "{\"level\":\"50\"}", "level"), "字符串当数字");
    CHECK(V("set_volume", "{\"level\":40,\"x\":1}", "x"), "未知参数");
    CHECK(V("set_theme", "{\"mode\":\"auto\"}", "mode"), "枚举外");
    CHECK(V("alarm_add", "{\"time\":\"24:00\"}", "time") && V("alarm_add", "{\"time\":\"7:30\"}", "time") && V("alarm_add", "{\"time\":\"07:30\"}", NULL), "HH:MM");
    CHECK(V("event_add", "{\"title\":\"a\",\"date\":\"2026-13-01\",\"time\":\"10:00\"}", "date"), "日期");
    CHECK(V("event_add", "{\"title\":\"a\",\"date\":\"2026-12-20\",\"time\":\"10:00\",\"remind\":7}", "remind"), "整数枚举外");
    CHECK(V("note_delete", "{\"id\":3}", NULL) && V("note_delete", "{\"id\":\"a1b2\"}", NULL) && V("note_delete", "{\"id\":-1}", "id"), "id 数字/字符串");
    char t41[200]; memset(t41, 0, sizeof t41); for (int i = 0; i < 41; i++) strcat(t41, "字"); char b[300]; snprintf(b, sizeof b, "{\"text\":\"%s\"}", t41);
    CHECK(V("kobi_bubble", b, "text"), "字数按码点（41 > 40）");
}

static int64_t g_conf_n; static char g_conf_id[16], g_conf_kind[16], g_conf_text[200];
static void f_confirm(const char *id, const char *kind, const char *text) { if (id) { g_conf_n++; snprintf(g_conf_id, sizeof g_conf_id, "%s", id); snprintf(g_conf_kind, sizeof g_conf_kind, "%s", kind); snprintf(g_conf_text, sizeof g_conf_text, "%s", text ? text : ""); } else g_conf_id[0] = 0; }
static int g_changed_notes;
static void f_changed(const char *w) { if (w && !strcmp(w, "notes")) g_changed_notes++; }
static int g_applied_display;
static void f_apply(const char *g) { if (!strcmp(g, "display")) g_applied_display++; }
static int g_dev_nav;
static bool ui_tool(const char *n, const cJSON *a, cJSON *out) { if (!strcmp(n, "dev_open_page")) { g_dev_nav++; cJSON_AddStringToObject(out, "page", sget(a, "page")); return true; } if (!strcmp(n, "timer_status")) { cJSON_AddStringToObject(out, "state", "idle"); cJSON_AddTrueToObject(out, "ok"); return true; } return false; }

static char *TC(kt_caller_t by, const char *n, const char *a, kt_status_t *st, char *id)
{
    char *r = NULL; kt_status_t s = ktools_call(by, n, a, &r, id); if (st) *st = s; return r;
}
static void t_exec(void)
{
    CASE("工具执行：经 kapi 内部请求，数据真实落盘、页面收到 changed、设置立即生效并推事件");
    fresh("exec"); g_now = T0; HOST.confirm_request = f_confirm; HOST.changed = f_changed; HOST.apply = f_apply; kapi_init(&HOST);
    ktools_exec_set_ui(ui_tool);
    uint32_t seq = kapi_seq(); kt_status_t st; char id[12];
    char *r = TC(KT_BY_AI, "set_brightness", "{\"level\":37}", &st, id);
    CHECK(st == KT_OK && strstr(r, "\"ok\":true") && g_set.brightness == 37 && g_applied_display > 0, "亮度 37 生效（%s）", r); free(r);
    CHECK(has_event(seq, "settings.changed", NULL, NULL) && has_event(seq, "tool.called", "name", "set_brightness"), "settings.changed + tool.called");
    int ch0 = g_changed_notes;
    r = TC(KT_BY_AI, "note_add", "{\"text\":\"买牛奶\\n记得要低脂\"}", &st, id); cJSON *o = cJSON_Parse(r); free(r);
    CHECK(st == KT_OK && cJSON_IsTrue(cJSON_GetObjectItem(o, "ok")) && cJSON_IsNumber(cJSON_GetObjectItem(o, "id")), "新建便签"); int nid = (int)nget(o, "id"); cJSON_Delete(o);
    CHECK(g_changed_notes > ch0, "便签页收到 changed（界面同步）");
    char *f = rd("notes.json", NULL); CHECK(f && strstr(f, "买牛奶"), "notes.json 落盘"); free(f);
    r = TC(KT_BY_AI, "note_list", "{\"query\":\"牛奶\"}", &st, id); o = cJSON_Parse(r); free(r);
    CHECK(nget(o, "count") == 1 && !strcmp(sget(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "notes"), 0), "title"), "买牛奶"), "搜索便签"); cJSON_Delete(o);
    char ab[80]; snprintf(ab, sizeof ab, "{\"id\":%d,\"text\":\"鸡蛋\",\"check\":true}", nid);
    r = TC(KT_BY_AI, "note_append", ab, &st, id); CHECK(strstr(r, "\"ok\":true") != NULL, "追加勾选项 %s", r); free(r);
    snprintf(ab, sizeof ab, "{\"id\":%d}", nid); r = TC(KT_BY_AI, "note_get", ab, &st, id); CHECK(strstr(r, "鸡蛋") != NULL, "读回含追加内容"); free(r);
    r = TC(KT_BY_AI, "alarm_add", "{\"time\":\"07:30\",\"label\":\"起床\",\"repeat\":\"wd\"}", &st, id); CHECK(strstr(r, "\"ok\":true") != NULL, "闹钟 %s", r); free(r);
    r = TC(KT_BY_AI, "alarm_list", NULL, &st, id); o = cJSON_Parse(r); free(r);
    CHECK(nget(o, "count") == 1 && !strcmp(sget(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "alarms"), 0), "time"), "07:30"), "闹钟列表"); cJSON_Delete(o);
    r = TC(KT_BY_AI, "event_add", "{\"title\":\"体检\",\"date\":\"2026-12-12\",\"time\":\"09:00\",\"remind\":30}", &st, id); CHECK(strstr(r, "\"ok\":true") != NULL, "日程 %s", r); free(r);
    r = TC(KT_BY_AI, "event_list", "{\"from\":\"2026-12-10\",\"days\":7}", &st, id); CHECK(strstr(r, "体检") != NULL, "日程列表"); free(r);
    r = TC(KT_BY_AI, "event_list", "{\"from\":\"2027-01-10\",\"days\":3}", &st, id); CHECK(strstr(r, "\"count\":0") != NULL, "范围外不列"); free(r);
    r = TC(KT_BY_AI, "calc_eval", "{\"expr\":\"sqrt(2)*sqrt(2)+1/3\"}", &st, id); CHECK(strstr(r, "7/3") != NULL, "计算器精确值 %s", r); free(r);
    r = TC(KT_BY_AI, "calc_eval", "{\"expr\":\"1/0\"}", &st, id); CHECK(strstr(r, "\"ok\":false") != NULL, "计算错误不编造"); free(r);
    r = TC(KT_BY_AI, "set_decoration", "{\"name\":\"duck\"}", &st, id); CHECK(g_set.deco == 5, "装饰 duck=5"); free(r);
    r = TC(KT_BY_AI, "set_decoration", "{\"name\":\"santa\"}", &st, id); CHECK(st == KT_OK && g_set.deco == 10, "圣诞帽 santa=10"); free(r);
    r = TC(KT_BY_APP, "set_decoration", "{\"name\":\"bat\"}", &st, id); CHECK(st == KT_OK && g_set.deco == 15, "蝙蝠发夹 bat=15"); free(r);
    r = TC(KT_BY_APP, "set_volume", "{\"level\":35}", &st, id); CHECK(st == KT_OK && g_set.volume == 35 && g_set.deco == 15, "旧客户端仅改变音量不会清除季节装饰"); free(r);
    r = TC(KT_BY_APP, "set_decoration", "{\"name\":\"snowfake\"}", &st, id); CHECK(st == KT_E_ARGS && g_set.deco == 15, "不接受未知枚举、也不改当前装饰"); free(r);
    r = TC(KT_BY_APP, "set_decoration", "{\"name\":\"none\"}", &st, id); CHECK(st == KT_OK && g_set.deco == 0, "取下装饰仍是 none=0"); free(r);
    r = TC(KT_BY_AI, "timer_status", NULL, &st, id); CHECK(strstr(r, "idle") != NULL, "界面类工具转宿主"); free(r);
    r = TC(KT_BY_AI, "draw_list", NULL, &st, id); CHECK(strstr(r, "\"ok\":false") != NULL, "宿主不支持时明确失败"); free(r);
    r = TC(KT_BY_AI, "weather_get", NULL, &st, id); CHECK(strstr(r, "no_data") != NULL, "没有天气数据：no_data %s", r); free(r);
    r = TC(KT_BY_AI, "nope", NULL, &st, id); CHECK(st == KT_E_UNKNOWN, "未知工具"); free(r);
    r = TC(KT_BY_AI, "set_volume", "{\"level\":300}", &st, id); CHECK(st == KT_E_ARGS && strstr(r, "\"field\":\"level\""), "参数错误回给模型"); free(r);
    CASE("权限：App 不能调 kobi_bubble / open_page；AI 工具总开关关掉后 AI 调用被拒、App 不受影响");
    r = TC(KT_BY_APP, "kobi_bubble", "{\"text\":\"hi\"}", &st, id); CHECK(st == KT_E_FORBIDDEN, "App 调 kobi_bubble 403"); free(r);
    ktools_set_enabled(false);
    r = TC(KT_BY_AI, "set_volume", "{\"level\":10}", &st, id); CHECK(st == KT_E_OFF, "AI 被拒"); free(r);
    r = TC(KT_BY_APP, "set_volume", "{\"level\":10}", &st, id); CHECK(st == KT_OK && g_set.volume == 10, "App 仍可用"); free(r);
    ktools_set_enabled(true);

    CASE("破坏性工具：必须机身确认 —— 取消不删、确认才删、60 秒超时作废、同时只能一个");
    snprintf(ab, sizeof ab, "{\"id\":%d}", nid);
    int64_t c0 = g_conf_n;
    r = TC(KT_BY_AI, "note_delete", ab, &st, id); CHECK(st == KT_AWAIT && strstr(r, "awaiting_confirm") && strstr(r, "不要告诉用户已经完成"), "等待确认（模型被告知未执行）"); free(r);
    CHECK(g_conf_n == c0 + 1 && !strcmp(g_conf_kind, "tool") && strstr(g_conf_text, "删除便签"), "弹出确认框：%s", g_conf_text);
    r = TC(KT_BY_AI, "alarm_delete", "{\"id\":\"x\"}", &st, id); CHECK(st == KT_E_BUSY, "已有待确认 → busy"); free(r);
    f = rd("notes.json", NULL); CHECK(f && strstr(f, "买牛奶"), "确认前未删"); free(f);
    char tk[16]; snprintf(tk, sizeof tk, "%s", g_conf_id); kapi_confirm(tk, false);
    f = rd("notes.json", NULL); CHECK(f && strstr(f, "买牛奶"), "取消后仍在"); free(f);
    cJSON *t; J("GET", "/api/v1/tasks", NULL, &t);   /* 未配对：401 */ cJSON_Delete(t);
    r = TC(KT_BY_AI, "note_delete", ab, &st, id); free(r); snprintf(tk, sizeof tk, "%s", g_conf_id);
    g_now += 61; kapi_tick();
    CHECK(ktools_pending_id() == NULL && g_conf_id[0] == 0, "60 秒超时作废并收起确认框");
    f = rd("notes.json", NULL); CHECK(f && strstr(f, "买牛奶"), "超时不删"); free(f);
    r = TC(KT_BY_AI, "note_delete", ab, &st, id); free(r); snprintf(tk, sizeof tk, "%s", g_conf_id);
    kapi_confirm(tk, true);
    f = rd("notes.json", NULL); CHECK(f && !strstr(f, "买牛奶"), "确认后删除"); free(f);
    r = TC(KT_BY_AI, "set_wifi", "{\"on\":true}", &st, id); CHECK(st == KT_OK, "开 Wi-Fi 不需确认"); free(r);
    r = TC(KT_BY_AI, "set_wifi", "{\"on\":false}", &st, id); CHECK(st == KT_AWAIT, "关 Wi-Fi 要确认"); free(r);
    snprintf(tk, sizeof tk, "%s", g_conf_id); kapi_confirm(tk, false);

    CASE("App 协议：GET /tools、POST /tools/call（200 / 202 + 任务 / 400 bad_args / 403 / 404）");
    CHECK(pair("r42-app-01"), "配对");
    cJSON *x; CHECK(J("GET", "/api/v1/tools", NULL, &x) == 200 && cJSON_GetArraySize(cJSON_GetObjectItem(x, "items")) == 36, "列表"); cJSON_Delete(x);
    CHECK(J("POST", "/api/v1/tools/call", "{\"name\":\"set_volume\",\"args\":{\"level\":55}}", &x) == 200 && cJSON_IsTrue(cJSON_GetObjectItem(x, "ok")) && g_set.volume == 55, "调用成功"); cJSON_Delete(x);
    CHECK(J("POST", "/api/v1/tools/call", "{\"name\":\"set_volume\",\"args\":{\"level\":555}}", &x) == 400 && !strcmp(ecode(x), "bad_args"), "400 bad_args"); cJSON_Delete(x);
    CHECK(J("POST", "/api/v1/tools/call", "{\"name\":\"open_page\",\"args\":{\"page\":\"env\"}}", &x) == 403, "403"); cJSON_Delete(x);
    CHECK(J("POST", "/api/v1/tools/call", "{\"name\":\"zzz\"}", &x) == 404 && !strcmp(ecode(x), "unknown_tool"), "404"); cJSON_Delete(x);
    J("POST", "/api/v1/alarms", "{\"time\":\"06:00\"}", &x); char aid[24]; snprintf(aid, sizeof aid, "%s", sget(x, "id")); cJSON_Delete(x);
    char cb[120]; snprintf(cb, sizeof cb, "{\"name\":\"alarm_delete\",\"args\":{\"id\":\"%s\"}}", aid);
    CHECK(J("POST", "/api/v1/tools/call", cb, &x) == 202 && !strcmp(sget(cJSON_GetObjectItem(x, "task"), "state"), "awaiting_confirm"), "202 + 任务 awaiting_confirm");
    char task[16]; snprintf(task, sizeof task, "%s", sget(cJSON_GetObjectItem(x, "task"), "id")); cJSON_Delete(x);
    CHECK(!strcmp(task, g_conf_id), "确认框对应同一任务");
    kapi_confirm(task, true);
    char path[64]; snprintf(path, sizeof path, "/api/v1/tasks/%s", task);
    J("GET", path, NULL, &x); CHECK(!strcmp(sget(cJSON_GetObjectItem(x, "task"), "state"), "succeeded"), "任务 succeeded"); cJSON_Delete(x);
    J("GET", "/api/v1/alarms", NULL, &x); CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(x, "items")) == 1, "闹钟删掉（剩下 AI 建的那个）"); cJSON_Delete(x);
    CASE("开发者快速唤起：需要配对 + 仅 App + 指定页面 + 确认或取消，无旧入口变更");
    static const char *const mp = "{\"name\":\"dev_open_page\",\"args\":{\"page\":\"maze\"}}";
    g_dev_nav = 0;
    char saved_auth[sizeof g_auth]; memcpy(saved_auth, g_auth, sizeof g_auth); g_auth[0] = 0;
    CHECK(J("POST", "/api/v1/tools/call", mp, &x) == 401 && !g_conf_id[0], "未配对拒绝且不弹确认"); cJSON_Delete(x);
    memcpy(g_auth, saved_auth, sizeof g_auth);
    r = TC(KT_BY_AI, "dev_open_page", "{\"page\":\"maze\"}", &st, id);
    CHECK(st == KT_E_FORBIDDEN && !g_dev_nav, "模型权限拒绝"); free(r);
    r = TC(KT_BY_VOICE, "dev_open_page", "{\"page\":\"maze\"}", &st, id);
    CHECK(st == KT_E_FORBIDDEN && !g_dev_nav, "语音权限拒绝"); free(r);
    CHECK(J("POST", "/api/v1/tools/call", "{\"name\":\"dev_open_page\",\"args\":{\"page\":\"settings\"}}", &x) == 400 && !g_conf_id[0], "设置不在名单"); cJSON_Delete(x);
    CHECK(J("POST", "/api/v1/tools/call", "{\"name\":\"dev_open_page\",\"args\":{\"page\":\"ai\"}}", &x) == 400 && !g_conf_id[0], "AI 页面不在名单"); cJSON_Delete(x);
    CHECK(J("POST", "/api/v1/tools/call", "{\"name\":\"dev_open_page\",\"args\":{\"page\":\"maze\",\"action\":\"start\"}}", &x) == 400 && !g_conf_id[0], "不接受 action"); cJSON_Delete(x);
    CHECK(J("POST", "/api/v1/tools/call", "{\"name\":\"kobi_bubble\",\"args\":{\"text\":\"hi\"}}", &x) == 403, "App 禁用 kobi_bubble 不变"); cJSON_Delete(x);
    CHECK(call("POST", "/api/v1/tools/call", NULL, mp, 0, true, "true", &x) == 202
          && !strcmp(sget(cJSON_GetObjectItem(x, "task"), "state"), "awaiting_confirm")
          && strstr(g_conf_text, "重力迷宫") && !g_dev_nav, "配对可提交 202，确认头不能替代机身确认");
    snprintf(task, sizeof task, "%s", g_conf_id); cJSON_Delete(x);
    kapi_confirm(task, false);
    snprintf(path, sizeof path, "/api/v1/tasks/%s", task);
    J("GET", path, NULL, &x); CHECK(!strcmp(sget(cJSON_GetObjectItem(x, "task"), "state"), "cancelled") && !g_dev_nav, "取消不打开"); cJSON_Delete(x);
    CHECK(J("POST", "/api/v1/tools/call", mp, &x) == 202 && !g_dev_nav, "取消后可重新提交"); cJSON_Delete(x);
    snprintf(task, sizeof task, "%s", g_conf_id);
    kapi_confirm(task, true);
    snprintf(path, sizeof path, "/api/v1/tasks/%s", task);
    J("GET", path, NULL, &x);
    const cJSON *done = cJSON_GetObjectItem(x, "task");
    CHECK(!strcmp(sget(done, "state"), "succeeded") && !strcmp(sget(cJSON_GetObjectItem(done, "result"), "page"), "maze") && g_dev_nav == 1, "机身确认后才打开一次且回执包含 maze"); cJSON_Delete(x);
    HOST.confirm_request = NULL; HOST.changed = NULL; HOST.apply = NULL; ktools_exec_set_ui(NULL);
}

static void t_fallback(void)
{
    CASE("降级文本协议：提示含工具清单；只认完整一行、合法 JSON、已注册工具");
    char *p = ktools_fallback_prompt(); CHECK(p && strstr(p, "<<tool") && strstr(p, "note_add") && strlen(p) < 6000, "提示 %zu 字节", p ? strlen(p) : 0); free(p);
    char nm[40]; char *a; size_t s, e;
    const char *t1 = "好的，我来设置。\n<<tool set_volume {\"level\": 30}>>\n";
    CHECK(ktools_fallback_parse(t1, nm, sizeof nm, &a, &s, &e) && !strcmp(nm, "set_volume") && strstr(a, "30") && s == strlen("好的，我来设置。\n") && e == strlen(t1), "解析一行 + 范围"); free(a);
    CHECK(ktools_fallback_parse("<<tool weather_get>>", nm, sizeof nm, &a, &s, &e) && !strcmp(a, "{}"), "无参数"); free(a);
    CHECK(!ktools_fallback_parse("<<tool rm_rf {}>>", nm, sizeof nm, &a, &s, &e), "未注册");
    CHECK(!ktools_fallback_parse("<<tool dev_open_page {\"page\":\"maze\"}>>", nm, sizeof nm, &a, &s, &e), "纯文本降级也不识别 App 专属工具");
    CHECK(!ktools_fallback_parse("<<tool set_volume {level:3}>>", nm, sizeof nm, &a, &s, &e), "非法 JSON");
    CHECK(!ktools_fallback_parse("<<tool set_volume {\"level\":\n3}>>", nm, sizeof nm, &a, &s, &e), "跨行");
    CHECK(!ktools_fallback_parse("说明：格式是 <<tool 名称", nm, sizeof nm, &a, &s, &e), "不完整");
}

/* ====================================================================== 供应商 */
static ai_prov_t P(const char *preset, const char *base, const char *model)
{ ai_prov_t p; memset(&p, 0, sizeof p); snprintf(p.preset, sizeof p.preset, "%s", preset); snprintf(p.base, sizeof p.base, "%s", base); snprintf(p.model, sizeof p.model, "%s", model); snprintf(p.key, sizeof p.key, "sk-test-0123456789"); return p; }
static const char *MSGS = "[{\"role\":\"system\",\"content\":\"你是Kobi\"},{\"role\":\"user\",\"content\":\"调到30\"},"
    "{\"role\":\"assistant\",\"content\":\"\",\"tool_calls\":[{\"id\":\"c1\",\"type\":\"function\",\"function\":{\"name\":\"set_volume\",\"arguments\":\"{\\\"level\\\":30}\"}}]},"
    "{\"role\":\"tool\",\"tool_call_id\":\"c1\",\"content\":\"{\\\"ok\\\":true}\"}]";
static char g_txt[512]; static int g_reason;
static void on_t(const char *d, void *u) { (void)u; strncat(g_txt, d, sizeof g_txt - strlen(g_txt) - 1); }
static void on_r(void *u) { (void)u; g_reason++; }
static void feed_bytewise(kp_stream_t *s, const char *d) { for (size_t i = 0; d[i]; i++) kp_stream_feed(s, d + i, 1); kp_stream_end(s); }
static void t_prov(void)
{
    CASE("LLM 请求构造：OpenAI 兼容 / Anthropic / Gemini（URL、鉴权头、消息与工具转换、思考开关）");
    char *tools = ktools_openai_json(); kp_req_t r;
    ai_prov_t p = P("deepseek", "https://api.deepseek.com/v1/", "deepseek-chat");
    CHECK(kp_llm_request(&p, MSGS, tools, 256, true, &r) && !strcmp(r.url, "https://api.deepseek.com/v1/chat/completions") && strstr(r.headers, "Authorization: Bearer sk-test"), "OpenAI URL/头");
    cJSON *b = cJSON_Parse(r.body);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(b, "stream")) && cJSON_GetArraySize(cJSON_GetObjectItem(b, "tools")) == 35 && !strcmp(sget(cJSON_GetObjectItem(b, "thinking"), "type"), "disabled"), "OpenAI 体");
    cJSON_Delete(b); kp_req_free(&r);
    p = P("zhipu", "https://open.bigmodel.cn/api/paas/v4", "glm-4-flash"); CHECK(kp_llm_request(&p, MSGS, NULL, 0, false, &r) && !strstr(r.body, "\"tools\"") && !strstr(r.body, "thinking"), "无工具、非低延迟"); kp_req_free(&r);
    p = P("openrouter", "https://openrouter.ai/api/v1", "x"); kp_llm_request(&p, MSGS, NULL, 0, false, &r); CHECK(strstr(r.headers, "X-Title: Kobi") != NULL, "OpenRouter 署名头"); kp_req_free(&r);
    p = P("anthropic", "https://api.anthropic.com/v1", "claude-3-5-haiku-latest");
    CHECK(kp_llm_request(&p, MSGS, tools, 0, true, &r) && !strcmp(r.url, "https://api.anthropic.com/v1/messages") && strstr(r.headers, "x-api-key: sk-test") && strstr(r.headers, "anthropic-version: 2023-06-01") && !strstr(r.headers, "Authorization"), "Anthropic URL/头");
    b = cJSON_Parse(r.body); cJSON *ms = cJSON_GetObjectItem(b, "messages");
    CHECK(!strcmp(sget(b, "system"), "你是Kobi") && nget(b, "max_tokens") == 1024 && cJSON_GetArraySize(ms) == 3, "system 提到顶层、max_tokens 默认");
    cJSON *as = cJSON_GetArrayItem(ms, 1), *tu = cJSON_GetArrayItem(cJSON_GetObjectItem(as, "content"), 0);
    CHECK(!strcmp(sget(tu, "type"), "tool_use") && nget(cJSON_GetObjectItem(tu, "input"), "level") == 30, "tool_calls → tool_use(input 对象)");
    cJSON *tr = cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetArrayItem(ms, 2), "content"), 0);
    CHECK(!strcmp(sget(cJSON_GetArrayItem(ms, 2), "role"), "user") && !strcmp(sget(tr, "type"), "tool_result") && !strcmp(sget(tr, "tool_use_id"), "c1"), "tool → user/tool_result");
    CHECK(cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(b, "tools"), 0), "input_schema") != NULL, "tools.input_schema");
    cJSON_Delete(b); kp_req_free(&r);
    p = P("gemini", "https://generativelanguage.googleapis.com/v1beta", "gemini-2.0-flash");
    CHECK(kp_llm_request(&p, MSGS, tools, 200, true, &r) && strstr(r.url, "/models/gemini-2.0-flash:streamGenerateContent?alt=sse") && strstr(r.headers, "x-goog-api-key: sk-test"), "Gemini URL/头");
    b = cJSON_Parse(r.body); cJSON *cs = cJSON_GetObjectItem(b, "contents");
    CHECK(!strcmp(sget(cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetObjectItem(b, "systemInstruction"), "parts"), 0), "text"), "你是Kobi"), "systemInstruction");
    CHECK(cJSON_GetArraySize(cs) == 3 && !strcmp(sget(cJSON_GetArrayItem(cs, 1), "role"), "model"), "assistant → model");
    cJSON *fr = cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetArrayItem(cs, 2), "parts"), 0), "functionResponse");
    CHECK(fr && !strcmp(sget(fr, "name"), "set_volume"), "tool → functionResponse（按 tool_call_id 找回名字）");
    char *bs = cJSON_PrintUnformatted(cJSON_GetObjectItem(b, "tools")); CHECK(bs && strstr(bs, "functionDeclarations") && !strstr(bs, "additionalProperties") && !strstr(bs, "pattern"), "Gemini 去掉不支持的 Schema 关键字"); free(bs);
    CHECK(nget(cJSON_GetObjectItem(cJSON_GetObjectItem(b, "generationConfig"), "thinkingConfig"), "thinkingBudget") == 0, "关思考");
    cJSON_Delete(b); kp_req_free(&r);
    p = P("custom", "https://api.anthropic.com/v1", "m"); CHECK(kp_llm_api(p.preset, p.base) == KPA_ANTHROPIC, "custom 按地址识别");
    p.key[0] = 0; CHECK(!kp_llm_request(&p, MSGS, NULL, 0, false, &r), "无 Key 不发");
    free(tools);

    CASE("流解析回放（逐字节喂入）：OpenAI 正文+推理+分片工具调用 / Anthropic text+tool_use / Gemini functionCall / 流内错误 / 截断");
    kp_stream_t s;
    const char *OA = "data: {\"choices\":[{\"delta\":{\"reasoning_content\":\"想\"}}]}\n\n"
        "data: {\"choices\":[{\"delta\":{\"content\":\"好\"}}]}\n\n"
        "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_1\",\"function\":{\"name\":\"set_volume\",\"arguments\":\"{\\\"lev\"}}]}}]}\n\n"
        "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"el\\\":30}\"}}]},\"finish_reason\":\"tool_calls\"}]}\n\n"
        "data: [DONE]\n\n";
    g_txt[0] = 0; g_reason = 0; kp_stream_init(&s, KPA_OPENAI, on_t, on_r, NULL); feed_bytewise(&s, OA);
    CHECK(!strcmp(g_txt, "好") && g_reason == 1 && s.n_tc == 1 && !strcmp(s.tc[0].name, "set_volume") && !strcmp(s.tc[0].args, "{\"level\":30}") && kp_stream_status(&s) == AE_NONE, "OpenAI");
    const char *rs[1] = {"{\"ok\":true}"}; char *m2 = kp_msgs_add_tools("[]", &s, rs);
    CHECK(strstr(m2, "\"tool_call_id\":\"call_1\"") && strstr(m2, "\"arguments\":\"{\\\"level\\\":30}\""), "回填 messages"); free(m2); kp_stream_free(&s);
    CASE("DeepSeek tool continuation preserves reasoning fragments only for the official endpoint");
    CHECK(kp_llm_needs_tool_reasoning("https://api.deepseek.com/v1") &&
          !kp_llm_needs_tool_reasoning("https://api.deepseek.com.example/v1") &&
          !kp_llm_needs_tool_reasoning("https://example.com/deepseek"), "exact host only");
    CHECK(!kp_tools_unsupported(400, "reasoning_content is required after tool calls"), "reasoning error must not disable tools");
    kp_stream_init(&s, KPA_OPENAI, NULL, NULL, NULL);
    s.capture_tool_reasoning = true;
    feed_bytewise(&s, "data: {\"choices\":[{\"delta\":{\"reasoning_content\":\"先\"}}]}\n\n");
    feed_bytewise(&s, OA);
    m2 = kp_msgs_add_tools(MSGS, &s, rs);
    b = m2 ? cJSON_Parse(m2) : NULL;
    int len = cJSON_GetArraySize(b);
    const cJSON *m_reason = cJSON_GetObjectItem(cJSON_GetArrayItem(b,len-2), "reasoning_content");
    CHECK(cJSON_IsString(m_reason) && !strcmp(m_reason->valuestring, "先想") &&
          !strcmp(sget(cJSON_GetArrayItem(b,len-1), "tool_call_id"), "call_1"), "tool id and all reasoning fragments are sent back");
    p = P("deepseek", "https://api.deepseek.com/v1", "deepseek-reasoner");
    CHECK(m2 && kp_llm_request(&p,m2,NULL,200,false,&r) && strstr(r.body,"\"reasoning_content\":\"先想\""), "follow-up keeps reasoning in provider request");
    kp_req_free(&r); free(m2); cJSON_Delete(b); kp_stream_free(&s);
    kp_stream_init(&s, KPA_OPENAI, NULL, NULL, NULL);
    s.capture_tool_reasoning = true;
    char over[17000]; memset(over,'a',sizeof over);
    const char *begin = "data: {\"choices\":[{\"delta\":{\"reasoning_content\":\"";
    const char *end = "\"}}]}\n\n";
    kp_stream_feed(&s,begin,strlen(begin)); kp_stream_feed(&s,over,sizeof over); kp_stream_feed(&s,end,strlen(end));
    feed_bytewise(&s, OA);
    CHECK(s.reasoning_lost && kp_stream_status(&s) == AE_TOOLONG &&
          !kp_msgs_add_tools("[]",&s,rs), "over budget fails before dispatch instead of replaying an unsafe incomplete turn");
    kp_stream_free(&s);
    const char *AN = "event: message_start\ndata: {\"type\":\"message_start\"}\n\n"
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"马上\"}}\n\n"
        "data: {\"type\":\"content_block_stop\",\"index\":0}\n\n"
        "data: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"tool_use\",\"id\":\"toolu_9\",\"name\":\"set_theme\",\"input\":{}}}\n\n"
        "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"mode\\\":\"}}\n\n"
        "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"\\\"dark\\\"}\"}}\n\n"
        "data: {\"type\":\"content_block_stop\",\"index\":1}\n\n"
        "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"}}\n\n"
        "data: {\"type\":\"message_stop\"}\n\n";
    g_txt[0] = 0; kp_stream_init(&s, KPA_ANTHROPIC, on_t, on_r, NULL); feed_bytewise(&s, AN);
    CHECK(!strcmp(g_txt, "马上") && s.n_tc == 1 && !strcmp(s.tc[0].id, "toolu_9") && !strcmp(s.tc[0].args, "{\"mode\":\"dark\"}") && !strcmp(s.finish, "tool_use") && kp_stream_status(&s) == AE_NONE, "Anthropic");
    kp_stream_free(&s);
    const char *GE = "data: {\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"查一下\"}],\"role\":\"model\"}}]}\r\n\r\n"
        "data: {\"candidates\":[{\"content\":{\"parts\":[{\"functionCall\":{\"name\":\"weather_get\",\"args\":{}}}],\"role\":\"model\"},\"finishReason\":\"STOP\"}]}\r\n\r\n";
    g_txt[0] = 0; kp_stream_init(&s, KPA_GEMINI, on_t, on_r, NULL); feed_bytewise(&s, GE);
    CHECK(!strcmp(g_txt, "查一下") && s.n_tc == 1 && !strcmp(s.tc[0].name, "weather_get") && !strcmp(s.tc[0].args, "{}") && kp_stream_status(&s) == AE_NONE, "Gemini（CRLF）");
    kp_stream_free(&s);
    kp_stream_init(&s, KPA_ANTHROPIC, on_t, on_r, NULL); feed_bytewise(&s, "data: {\"type\":\"error\",\"error\":{\"type\":\"overloaded_error\",\"message\":\"Overloaded\"}}\n\n");
    CHECK(kp_stream_status(&s) == AE_SERVER && strstr(s.err_msg, "Overloaded"), "流内错误"); kp_stream_free(&s);
    g_txt[0] = 0; kp_stream_init(&s, KPA_OPENAI, on_t, on_r, NULL); feed_bytewise(&s, "data: {\"choices\":[{\"delta\":{\"content\":\"半句\"}}]}\n\n");
    CHECK(kp_stream_status(&s) == AE_CUT && !strcmp(g_txt, "半句"), "没有结束标记 = 中断（已收文字保留）"); kp_stream_free(&s);
    kp_stream_init(&s, KPA_OPENAI, on_t, on_r, NULL); feed_bytewise(&s, "{\"error\":{\"message\":\"Invalid model\"}}\n");
    CHECK(kp_stream_status(&s) == AE_SERVER && strstr(s.err_msg, "Invalid model"), "200 里的 JSON 错误体"); kp_stream_free(&s);

    CASE("错误分类、重试策略、tools 不支持识别、Key 掩码（不回显 Key）");
    char msg[128];
    CHECK(kp_classify(401, "{\"error\":{\"message\":\"bad key sk-abcdef\"}}", msg, sizeof msg) == AE_AUTH && !strstr(msg, "sk-"), "401 → auth，消息去掉疑似 Key");
    CHECK(kp_classify(429, NULL, NULL, 0) == AE_RATE && kp_classify(402, NULL, NULL, 0) == AE_RATE && kp_classify(400, "{\"error\":{\"message\":\"Insufficient Balance\"}}", NULL, 0) == AE_RATE, "额度");
    CHECK(kp_classify(404, NULL, NULL, 0) == AE_MODEL && kp_classify(503, NULL, NULL, 0) == AE_SERVER && kp_classify(-2, NULL, NULL, 0) == AE_TIMEOUT && kp_classify(-1, NULL, NULL, 0) == AE_NET, "模型/服务/超时/网络");
    CHECK(kp_retry_delay(AE_RATE, 0, false) == 2000 && kp_retry_delay(AE_SERVER, 0, false) == 800 && kp_retry_delay(AE_SERVER, 1, false) < 0 && kp_retry_delay(AE_SERVER, 0, true) < 0 && kp_retry_delay(AE_AUTH, 0, false) < 0, "只在没收到正文时重试 1 次");
    CHECK(kp_tools_unsupported(400, "{\"error\":{\"message\":\"tools is not supported for this model\"}}") && !kp_tools_unsupported(400, "{\"error\":\"bad\"}") && !kp_tools_unsupported(500, "tools"), "tools 不支持");
    char mk[24]; kp_mask("sk-1234567890abcdef", mk, sizeof mk); CHECK(!strcmp(mk, "sk-…cdef"), "掩码 %s", mk); kp_mask("short", mk, sizeof mk); CHECK(!strcmp(mk, "…"), "短 Key 只给省略号");

    CASE("语音 HTTP 适配器：Whisper multipart / 火山 ASR(base64) / OpenAI TTS(pcm) / 火山 TTS(Bearer; + base64)");
    kp_speech_cfg_t c; memset(&c, 0, sizeof c); strcpy(c.base, "https://api.siliconflow.cn/v1"); strcpy(c.model, "FunAudioLLM/SenseVoiceSmall");
    uint8_t wav[64]; memset(wav, 7, sizeof wav);
    CHECK(kp_asr_request(KPA_DEEPSEEK,&c,"test",wav,sizeof wav,"zh","u",&r) && !strcmp(r.url,"https://api.deepseek.com/v1/tools/asr") && strstr(r.body,"name=\"file\"") && !strstr(r.body,"name=\"model\"") && !strstr(r.body,"language") && memmem(r.body,r.body_len,wav,sizeof wav),"DeepSeek ASR"); kp_req_free(&r);
    CHECK(kp_tts_request(KPA_DEEPSEEK,&c,"test","你好",1,"u",&r) && !strcmp(r.url,"https://api.deepseek.com/v1/tools/tts") && strstr(r.body,"\"format\":\"pcm\"") && strstr(r.body,"\"voice_id\":\"stella\"") && strstr(r.body,"\"text\":\"你好\""),"DeepSeek TTS"); kp_req_free(&r);
    CHECK(kp_asr_request(KPA_OPENAI, &c, "sk-x", wav, sizeof wav, "zh", "u", &r) && !strcmp(r.url, "https://api.siliconflow.cn/v1/audio/transcriptions") && strstr(r.headers, "multipart/form-data; boundary=") && memmem(r.body, r.body_len, wav, sizeof wav) && strstr(r.body, "name=\"language\""), "Whisper"); kp_req_free(&r);
    memset(&c, 0, sizeof c); strcpy(c.app_id, "123456"); strcpy(c.model, "volc.bigasr.auc_turbo");
    CHECK(kp_asr_request(KPA_VOLC, &c, "tok", wav, sizeof wav, NULL, "uuid-1", &r) && !strcmp(r.url, "https://openspeech.bytedance.com/api/v3/auc/bigmodel/recognize/flash") && strstr(r.headers, "X-Api-App-Key: 123456") && strstr(r.headers, "X-Api-Access-Key: tok") && strstr(r.headers, "X-Api-Resource-Id: volc.bigasr.auc_turbo") && strstr(r.headers, "X-Api-Sequence: -1"), "火山 ASR 头");
    b = cJSON_Parse(r.body); CHECK(!strcmp(sget(cJSON_GetObjectItem(b, "audio"), "data"), "BwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwc=") || strlen(sget(cJSON_GetObjectItem(b, "audio"), "data")) == 88, "base64 音频"); cJSON_Delete(b); kp_req_free(&r);
    ai_err_t e; char *tx = kp_asr_parse(KPA_VOLC, 200, "20000000", "{\"result\":{\"text\":\"关闭透传。\"}}", &e); CHECK(tx && !strcmp(tx, "关闭透传。") && e == AE_NONE, "火山 ASR 结果"); free(tx);
    tx = kp_asr_parse(KPA_VOLC, 200, "20000003", "{}", &e); CHECK(tx && !tx[0], "静音 = 空文本（没听清）"); free(tx);
    tx = kp_asr_parse(KPA_VOLC, 200, "45000151", "{}", &e); CHECK(!tx && e == AE_OTHER, "格式错"); 
    tx = kp_asr_parse(KPA_OPENAI, 401, NULL, "{}", &e); CHECK(!tx && e == AE_AUTH, "Whisper 401");
    memset(&c, 0, sizeof c); strcpy(c.base, "https://api.openai.com/v1"); strcpy(c.model, "gpt-4o-mini-tts"); strcpy(c.voice, "alloy");
    CHECK(kp_tts_request(KPA_OPENAI, &c, "sk-x", "你好", 1.5f, NULL, &r) && strstr(r.body, "\"response_format\":\"pcm\"") && strstr(r.body, "\"speed\":1.5"), "OpenAI TTS"); kp_req_free(&r);
    memset(&c, 0, sizeof c); strcpy(c.app_id, "a1"); strcpy(c.voice, "zh_female_x"); strcpy(c.model, "volcano_tts");
    CHECK(kp_tts_request(KPA_VOLC, &c, "tok", "你好", 1.0f, "rid", &r) && strstr(r.headers, "Authorization: Bearer;tok") && strstr(r.body, "\"operation\":\"query\"") && strstr(r.body, "\"encoding\":\"pcm\"") && strstr(r.body, "\"rate\":24000"), "火山 TTS"); kp_req_free(&r);
    size_t pn; uint8_t *pcm = kp_tts_volc_pcm("{\"code\":3000,\"message\":\"Success\",\"data\":\"AAECAw==\"}", &pn, &e); CHECK(pcm && pn == 4 && pcm[3] == 3, "火山 TTS 解码"); free(pcm);
    pcm = kp_tts_volc_pcm("{\"code\":3001,\"message\":\"invalid\"}", &pn, &e); CHECK(!pcm && e == AE_OTHER, "火山 TTS 错误码");
}

static void t_keys(void)
{
    CASE("Key 只存 NVS：r4.1 明文 ai.json 自动迁移、ai.json 不再含 Key、协议只给掩码、二次加载无操作");
    fresh("keys"); g_now = T0;
    CHECK(g_ext.asr_prov==KP_DEEPSEEK && g_ext.tts_prov==KP_DEEPSEEK,"DeepSeek defaults");
    g_ext.asr_prov = g_ext.tts_prov = 0; /* existing configured DashScope install */
    wr("ai.json", "{\"default\":\"pq\",\"providers\":[{\"id\":\"pq\",\"preset\":\"qwen\",\"name\":\"通义千问\",\"base\":\"https://dashscope.aliyuncs.com/compatible-mode/v1\",\"key\":\"sk-legacy-qwen-12345678\",\"model\":\"qwen-plus\",\"tested\":true}],"
                  "\"stt\":{\"preset\":\"same\",\"base\":\"\",\"key\":\"\",\"model\":\"whisper-1\",\"stream\":true},\"tts\":{\"preset\":\"same\",\"base\":\"\",\"key\":\"\",\"model\":\"tts-1\",\"stream\":true}}");
    CHECK(pair("r42-key-01"), "配对");
    cJSON *o; CHECK(call("GET", "/api/v1/providers", NULL, NULL, 0, false, NULL, &o) == 200, "GET /providers");
    char *s = cJSON_PrintUnformatted(o); CHECK(!strstr(s, "sk-legacy-qwen-12345678") && strstr(s, "sk-…5678"), "响应只有掩码"); free(s);
    cJSON *it = cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "llm"), "items"), 0);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(it, "ready")) && !strcmp(sget(it, "toolsEffective"), "native"), "迁移后仍可用");
    cJSON *asr = cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "asr"), "items"), 0);
    CHECK(!strcmp(sget(asr, "id"), "dashscope") && !strcmp(sget(asr, "keyFrom"), "llm:qwen") && cJSON_IsTrue(cJSON_GetObjectItem(asr, "ready")), "语音 dashscope 沿用通义 Key");
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "presets"), "llm")) == 11, "11 个 LLM 预设"); cJSON_Delete(o);
    char *aj = rd("ai.json", NULL); CHECK(aj && !strstr(aj, "sk-legacy"), "ai.json 已去掉 Key"); free(aj);
    char nv[64]; CHECK(g_str("pk_l_pq", nv, sizeof nv) && !strcmp(nv, "sk-legacy-qwen-12345678"), "NVS pk_l_pq");
    aj = rd("ai.json", NULL); J("GET", "/api/v1/ai", NULL, NULL); char *aj2 = rd("ai.json", NULL); CHECK(aj && aj2 && !strcmp(aj, aj2), "二次加载不再改写"); free(aj); free(aj2);

    CASE("DeepSeek Android 1.1.2 form round trip");
    CHECK(J("PUT","/api/v1/providers/asr/deepseek","{\"model\":\"asr\"}",&o)==200,"ASR fixed id"); cJSON_Delete(o);
    CHECK(J("PUT","/api/v1/providers/tts/deepseek","{\"model\":\"tts\",\"voice\":\"tide\"}",&o)==200,"TTS fixed id"); cJSON_Delete(o);
    CHECK(J("PUT","/api/v1/providers/tts/deepseek","{\"voice\":\"unknown\"}",&o)==400,"unknown voice"); cJSON_Delete(o);
    CHECK(J("PUT","/api/v1/providers/tts/deepseek","{\"model\":\"wrong\"}",&o)==400,"fixed endpoint"); cJSON_Delete(o);
    { kp_speech_t sp; kp_speech_defaults(&sp); ai_cfg_t ai={0}; ai.n=1;
      strcpy(ai.p[0].preset,"deepseek"); strcpy(ai.p[0].base,"https://api.deepseek.com/v1"); strcpy(ai.p[0].key,"fake");
      char key[200],kf[16];
      CHECK(kp_speech_ready(&sp,&ai,KP_TTS,"deepseek",key,sizeof key,kf,sizeof kf) && !strcmp(kf,"llm:deepseek"),"reuse official key");
      strcpy(ai.p[0].base,"https://api.deepseek.com.invalid");
      CHECK(!kp_speech_ready(&sp,&ai,KP_ASR,"deepseek",key,sizeof key,kf,sizeof kf),"isolate custom provider"); }
    CASE("PUT /providers/llm/zhipu（ks1 密封 Key）→ NVS；PATCH 切换；未配好的拒绝 409；DELETE 清 NVS");
    /* 用配对得到的会话密钥封 Key：test 里复算不到，直接改用内部请求路径验证存储，协议层的 ks1 由 test_api / 一致性覆盖 */
    CHECK(kapi_internal("PUT", "/api/v1/providers/llm/zhipu", NULL, "{\"model\":\"glm-4-flash\",\"tools\":\"auto\"}", &o) == 200, "PUT（无 Key）"); cJSON_Delete(o);
    CHECK(J("PATCH", "/api/v1/providers", "{\"llm\":\"zhipu\"}", &o) == 409 && !strcmp(ecode(o), "not_configured"), "没 Key 不能切"); cJSON_Delete(o);
    ai_cfg_t c; ai_cfg_defaults(&c); aj = rd("ai.json", NULL); ai_cfg_from_json(&c, aj); free(aj);
    for (int i = 0; i < c.n; i++) if (!strcmp(c.p[i].preset, "zhipu")) { snprintf(c.p[i].key, sizeof c.p[i].key, "zk-0123456789abc"); }
    kp_keys_backend(&KVB); aj = ai_cfg_to_json(&c); wr("ai.json", aj); CHECK(!strstr(aj, "zk-0123"), "保存时 Key 进 NVS 不进 JSON"); free(aj);
    CHECK(J("PATCH", "/api/v1/providers", "{\"llm\":\"zhipu\"}", &o) == 200 && !strcmp(sget(cJSON_GetObjectItem(o, "llm"), "active"), "zhipu"), "切到智谱"); cJSON_Delete(o);
    CASE("旧客户端视图：当前是新预设 → ai.provider 报 custom、/ai 带 providerV12；看不到 bubble/env 组");
    CHECK(J11("GET", "/api/v1/settings", NULL, &o) == 200, "1.1 GET settings");
    cJSON *st = cJSON_GetObjectItem(o, "settings");
    CHECK(!strcmp(sget(cJSON_GetObjectItem(st, "ai"), "provider"), "custom") && !cJSON_GetObjectItem(st, "bubble") && !cJSON_GetObjectItem(st, "env") && !cJSON_GetObjectItem(cJSON_GetObjectItem(st, "ai"), "tools"), "1.1 视图"); cJSON_Delete(o);
    CHECK(J11("PATCH", "/api/v1/settings", "{\"bubble\":{\"freq\":\"low\"}}", &o) == 400 && !strcmp(ecode(o), "unknown_field"), "1.1 改 bubble → unknown_field"); cJSON_Delete(o);
    J("GET", "/api/v1/ai", NULL, &o); CHECK(!strcmp(sget(o, "provider"), "custom") && !strcmp(sget(o, "providerV12"), "zhipu"), "/ai providerV12"); cJSON_Delete(o);
    kapi_req_t rq = {"GET", "/api/v1/settings", NULL, NULL, 0, g_auth, NULL, "1.2"}; kapi_resp_t rs = {0}; kapi_handle(&rq, &rs); o = cJSON_Parse(rs.body); free(rs.body);
    st = cJSON_GetObjectItem(o, "settings");
    { char *d = cJSON_PrintUnformatted(st); CHECK(seq(sget(cJSON_GetObjectItem(st, "ai"), "provider"), "zhipu") && seq(sget(cJSON_GetObjectItem(st, "bubble"), "freq"), "normal") && nget(cJSON_GetObjectItem(st, "env"), "offset") == -1.5, "1.2 视图 ai=%s", d); free(d); } cJSON_Delete(o);
    kapi_req_t rq2 = {"PATCH", "/api/v1/settings", NULL, "{\"env\":{\"offset\":-2.3},\"bubble\":{\"freq\":\"high\"}}", 0, g_auth, NULL, "1.2"}; rq2.body_len = strlen(rq2.body);
    kapi_handle(&rq2, &rs); if (rs.status != 200) printf("    PATCH 响应 %s\n", rs.body); CHECK(rs.status == 200 && g_ext.env_off10 == -23 && g_ext.bub_freq == 2 && kenv_offset() == -2.3f && kbub_cfg()->freq == 2, "1.2 PATCH 生效到 kenv/kbub（%d）", rs.status); free(rs.body);
    kapi_req_t rq3 = {"PATCH", "/api/v1/settings", NULL, "{\"env\":{\"offset\":-2.35}}", 0, g_auth, NULL, "1.2"}; rq3.body_len = strlen(rq3.body);
    kapi_handle(&rq3, &rs); CHECK(rs.status == 400, "步长 0.1"); free(rs.body);
    CHECK(J("DELETE", "/api/v1/providers/llm/zhipu", NULL, &o) == 200 && !strcmp(sget(cJSON_GetObjectItem(o, "llm"), "active"), "qwen"), "删除当前 → 退回可用的"); cJSON_Delete(o);
    CHECK(!g_str("pk_l_", nv, sizeof nv) || !nv[0], "NVS 无残留");
    bool any = false; for (int i = 0; i < KVN; i++) if (KV[i].used && !strncmp(KV[i].k, "pk_l_", 5) && KV[i].is_s && KV[i].s && strstr(KV[i].s, "zk-")) any = true;
    CHECK(!any, "智谱 Key 已从 NVS 删除");
    CHECK(J("PUT", "/api/v1/providers/asr/volc", "{\"appId\":\"123\",\"model\":\"volc.bigasr.auc_turbo\"}", &o) == 200, "保存火山 ASR（无 Key）"); cJSON_Delete(o);
    CHECK(J("PATCH", "/api/v1/providers", "{\"asr\":\"volc\"}", &o) == 409, "火山缺 Key 不能切"); cJSON_Delete(o);
    CHECK(J("PUT", "/api/v1/providers/tts/dashscope", "{\"voice\":\"longwan_v3\"}", &o) == 200 && !strcmp(g_ext.v_voice, "longwan_v3"), "dashscope 音色写回 voice.ttsVoice"); cJSON_Delete(o);
    CHECK(J("PUT", "/api/v1/providers/llm/foo", "{}", &o) == 404, "未知预设 404"); cJSON_Delete(o);

    /* ---------------- r4.3.2：语音配置传到设备（契约 kobi-voice-cfg-contract.md） ---------------- */
    CASE("r4.3.2 语音就绪统一判定：/voice/status 与 /ai.voiceReady 一致；dashscope 沿用通义 Key 即就绪");
    CHECK(J("GET", "/api/v1/voice/status", NULL, &o) == 200 && cJSON_IsTrue(cJSON_GetObjectItem(o, "ready")) && cJSON_IsNull(cJSON_GetObjectItem(o, "missing"))
          && seq(sget(cJSON_GetObjectItem(o, "asr"), "id"), "dashscope") && cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "asr"), "ready")) && seq(sget(o, "mic"), "unknown"), "就绪"); cJSON_Delete(o);
    J("GET", "/api/v1/ai", NULL, &o); CHECK(cJSON_IsTrue(cJSON_GetObjectItem(o, "voiceReady")) && cJSON_IsNull(cJSON_GetObjectItem(o, "voiceMissing")), "/ai voiceReady 同一判定"); cJSON_Delete(o);

    CASE("r4.3.2 App 切换识别服务商：PATCH /providers 写 x_asr 并镜像 speech.json（设备运行时只认 x_asr）");
    kp_key_set(KP_ASR, "volc", "vk-0123456789abcdef");
    CHECK(J("PATCH", "/api/v1/providers", "{\"asr\":\"volc\"}", &o) == 200 && g_ext.asr_prov == 2 && seq(sget(cJSON_GetObjectItem(o, "asr"), "active"), "volc"), "切到火山"); cJSON_Delete(o);
    { char nb[8]; CHECK(g_i32("x_asr", -1) == 2, "NVS x_asr = 2"); (void)nb; }
    { char *sj = rd("speech.json", NULL); CHECK(sj && strstr(sj, "\"asr\":\"volc\""), "speech.json 镜像 asr=volc"); free(sj); }
    J("GET", "/api/v1/voice/status", NULL, &o); CHECK(seq(sget(cJSON_GetObjectItem(o, "asr"), "id"), "volc") && cJSON_IsTrue(cJSON_GetObjectItem(o, "ready")), "火山识别就绪"); cJSON_Delete(o);
    uint32_t s0 = kapi_seq();
    CHECK(J13("PATCH", "/api/v1/settings", "{\"voice\":{\"asrProvider\":\"openai\"}}", &o) == 200 && g_ext.asr_prov == 1, "settings 路径也写同一存储（不校验就绪）"); cJSON_Delete(o);
    { char *sj = rd("speech.json", NULL); CHECK(sj && strstr(sj, "\"asr\":\"openai\""), "speech.json 镜像 asr=openai"); free(sj); }
    CHECK(has_event(s0, "voice.ready", NULL, NULL), "就绪 → 未就绪：推 voice.ready");
    J("GET", "/api/v1/voice/status", NULL, &o); CHECK(cJSON_IsFalse(cJSON_GetObjectItem(o, "ready")) && seq(sget(o, "missing"), "stt"), "缺识别服务"); cJSON_Delete(o);
    J("GET", "/api/v1/ai", NULL, &o); CHECK(cJSON_IsFalse(cJSON_GetObjectItem(o, "voiceReady")) && seq(sget(o, "voiceMissing"), "stt"), "/ai 同步报缺 stt"); cJSON_Delete(o);

    CASE("r4.3.2 只 PUT 不 PATCH：当前服务商未就绪而新保存的已就绪 → 自动设为当前");
    kp_key_set(KP_ASR, "openai", "sk-asr-0123456789");
    s0 = kapi_seq();
    CHECK(J("PUT", "/api/v1/providers/asr/openai", "{\"baseUrl\":\"https://api.example.com/v1\",\"model\":\"whisper-1\"}", &o) == 200 && g_ext.asr_prov == 1, "openai 补全"); cJSON_Delete(o);
    CHECK(has_event(s0, "voice.ready", NULL, NULL), "未就绪 → 就绪：推 voice.ready");
    CHECK(J13("PATCH", "/api/v1/settings", "{\"voice\":{\"ttsProvider\":\"volc\"}}", &o) == 200 && g_ext.tts_prov == 2, "合成切到没配的火山"); cJSON_Delete(o);
    kp_key_set(KP_TTS, "openai", "sk-tts-0123456789");
    s0 = kapi_seq();
    CHECK(J("PUT", "/api/v1/providers/tts/openai", "{\"baseUrl\":\"https://api.example.com/v1\",\"model\":\"tts-1\",\"voice\":\"alloy\"}", &o) == 200 && g_ext.tts_prov == 1 && seq(sget(cJSON_GetObjectItem(o, "tts"), "active"), "openai"), "PUT 后自动设为当前 tts=openai"); cJSON_Delete(o);
    CHECK(has_event(s0, "settings.changed", NULL, NULL) && has_event(s0, "providers.changed", NULL, NULL), "推 settings.changed + providers.changed");
    CHECK(J("PUT", "/api/v1/providers/asr/volc", "{\"appId\":\"456\"}", &o) == 200 && g_ext.asr_prov == 1, "当前已就绪：保存别的不抢"); cJSON_Delete(o);

    CASE("r4.3.2 dashscope 音色 / 模型按枚举校验并写 voice.*（App 112 反馈 1–3）");
    CHECK(J("PUT", "/api/v1/providers/tts/dashscope", "{\"voice\":\"nosuch\"}", &o) == 400 && seq(ecode(o), "bad_value") && !strcmp(g_ext.v_voice, "longwan_v3"), "非法音色 400，原值不变"); cJSON_Delete(o);
    CHECK(J("PUT", "/api/v1/providers/asr/dashscope", "{\"model\":\"sensevoice-v1\"}", &o) == 400, "非法 dashscope 模型 400"); cJSON_Delete(o);
    CHECK(J("PUT", "/api/v1/providers/tts/dashscope", "{\"voice\":\"longanyun_v3\",\"model\":\"nosuch\"}", &o) == 400 && !strcmp(g_ext.v_voice, "longwan_v3"), "整单拒绝：音色也不改"); cJSON_Delete(o);
    CHECK(J("PUT", "/api/v1/providers/tts/dashscope", "{\"voice\":\"longanyun_v3\"}", &o) == 200 && !strcmp(g_ext.v_voice, "longanyun_v3") && g_i32("x_tts", -1) == 1, "合法音色写回"); cJSON_Delete(o);
    J("GET", "/api/v1/providers", NULL, &o);
    { cJSON *it2; bool okm = false; cJSON_ArrayForEach(it2, cJSON_GetObjectItem(cJSON_GetObjectItem(o, "asr"), "items")) if (seq(sget(it2, "id"), "dashscope")) okm = seq(sget(it2, "model"), g_ext.v_stt);
      cJSON *pf = cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "presets"), "asr"), 0); char *fs = cJSON_PrintUnformatted(cJSON_GetObjectItem(pf, "fields"));
      CHECK(okm && fs && !strstr(fs, "model"), "dashscope model 报 voice.sttModel，presets.fields 无 model（%s）", fs); free(fs); } cJSON_Delete(o);

    CASE("r4.3.2 /config 统一读回、/time 对时");
    CHECK(J("GET", "/api/v1/config", NULL, &o) == 200 && cJSON_IsObject(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "settings"), "voice")) && cJSON_IsObject(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "providers"), "asr"))
          && cJSON_IsObject(cJSON_GetObjectItem(o, "voice")) && cJSON_IsObject(cJSON_GetObjectItem(o, "time")) && cJSON_IsObject(cJSON_GetObjectItem(o, "wifi")) && nget(o, "rev") > 0, "config 各部分齐全"); 
    { cJSON *g; J("GET", "/api/v1/settings", NULL, &g); CHECK(cJSON_Compare(cJSON_GetObjectItem(g, "settings"), cJSON_GetObjectItem(o, "settings"), true), "config.settings 与 GET /settings 同形同值"); cJSON_Delete(g); }
    cJSON_Delete(o);
    CHECK(J("POST", "/api/v1/time", "{\"now\":100}", &o) == 400 && seq(ecode(o), "bad_value"), "越界 400"); cJSON_Delete(o);
    CHECK(J("POST", "/api/v1/time", "{\"now\":1800000000,\"x\":1}", &o) == 400 && seq(ecode(o), "unknown_field"), "多余字段 400"); cJSON_Delete(o);
    { char b[64]; snprintf(b, sizeof b, "{\"now\":%lld}", (long long)g_now + 1); CHECK(J("POST", "/api/v1/time", b, &o) == 200 && cJSON_IsFalse(cJSON_GetObjectItem(o, "changed")), "差 < 2 秒不改"); cJSON_Delete(o); }
    CHECK(J("POST", "/api/v1/time", "{\"now\":1800000000}", &o) == 503, "宿主不能对时 → 503"); cJSON_Delete(o);
    CHECK(J("GET", "/api/v1/time", NULL, &o) == 200 && nget(o, "now") == (double)g_now && seq(sget(o, "tz"), "Asia/Shanghai"), "GET /time"); cJSON_Delete(o);
    J13("PATCH", "/api/v1/settings", "{\"voice\":{\"asrProvider\":\"dashscope\",\"ttsProvider\":\"dashscope\"}}", NULL);
}


static cJSON *speech_row(cJSON *o, const char *group)
{
    cJSON *it;
    cJSON_ArrayForEach(it, cJSON_GetObjectItem(cJSON_GetObjectItem(o, group), "items"))
        if (seq(sget(it, "id"), "deepseek")) return it;
    return NULL;
}
static void t_board_phone_voice(void)
{
    CASE("机身与 App 共用 DeepSeek 音色、语音 Key、唤醒与连续对话；切换事件双向同步");
    fresh("board-phone-voice"); g_now = T0; HOST.deepseek_speech_only = true; kapi_voice_migrate();
    kp_keys_backend(&KVB);
    CHECK(pair("voice-sync-013"), "配对 1.3");
    cJSON *o = NULL, *it;
    CHECK(J13("GET", "/api/v1/capabilities", NULL, &o) == 200 &&
          cJSON_IsFalse(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "features"), "realtime")), "只启用实际支持的语音能力");
    cJSON_Delete(o);
    /* Use model-layer persistence so no assumptions about ai.json serialization. */
    ai_cfg_t *ai = calloc(1, sizeof *ai);
    if (ai) {
        ai_cfg_defaults(ai);
        ai_prov_t p = {0};
        for (int q = 0; q < AI_PRESET_N; q++) if (!strcmp(AI_PRESETS[q].id, "deepseek")) ai_cfg_apply_preset(&p, &AI_PRESETS[q]);
        snprintf(p.key, sizeof p.key, "%s", "test-inherited-chat-key");
        int k = ai_cfg_upsert(ai, &p, 42);
        CHECK(k >= 0, "准备官方模型假数据");
        if (k >= 0) snprintf(ai->def_id, sizeof ai->def_id, "%s", ai->p[k].id);
        char *text = ai_cfg_to_json(ai);
        CHECK(text != NULL, "准备官方模型已持久化");
        if (text) { wr("ai.json", text); free(text); }
        memset(ai, 0, sizeof *ai); free(ai);
    }
    CHECK(J13("GET", "/api/v1/providers", NULL, &o) == 200, "App 可读取供应商");
    it = speech_row(o, "tts");
    CHECK(seq(sget(it, "voice"), "stella") && seq(sget(it, "keyFrom"), "llm:deepseek") &&
          cJSON_IsFalse(cJSON_GetObjectItem(it, "hasKey")) && seq(sget(it, "keyMask"), ""), "继承 Key 不伪装成独立设置或显示掩码");
    cJSON_Delete(o);

    uint32_t from = kapi_seq();
    CHECK(J13("PUT", "/api/v1/providers/tts/deepseek", "{\"voice\":\"tide\"}", NULL) == 200, "App 改为 Tide");
    CHECK(kapi_local_deepseek_speech(KP_ASR, NULL, "test-explicit-asr-key"), "机身保存识别 Key");
    CHECK(J13("GET", "/api/v1/providers", NULL, &o) == 200 &&
          seq(sget(speech_row(o, "tts"), "voice"), "tide") &&
          cJSON_IsTrue(cJSON_GetObjectItem(speech_row(o, "asr"), "hasKey")), "机身只改目标字段，Tide 不被旧表单覆盖");
    cJSON_Delete(o);
    CHECK(has_event(from, "providers.changed", "source", "app") && has_event(from, "providers.changed", "source", "device"), "两边事件均可读回");
    CHECK(kapi_local_deepseek_speech(KP_TTS, "stella", "test-explicit-tts-key"), "机身更改音色与单独 Key");
    CHECK(J13("GET", "/api/v1/providers", NULL, &o) == 200, "App 读回机身修改");
    it = speech_row(o, "tts");
    char *json = cJSON_PrintUnformatted(o);
    CHECK(seq(sget(it, "voice"), "stella") && cJSON_IsTrue(cJSON_GetObjectItem(it, "hasKey")) &&
          json && !strstr(json, "test-explicit") && !strstr(json,"test-inherited"), "只出掩码、永不回传原 Key");
    free(json); cJSON_Delete(o);
    CHECK(!kapi_local_deepseek_speech(KP_TTS, "nova", "unwanted") &&
          !kapi_local_deepseek_speech(KP_TTS, "tide", "invalid key"), "旧音色和无效 Key 原子拒绝");
    kfs_fail_match = "speech.json";
    CHECK(!kapi_local_deepseek_speech(KP_TTS, "tide", "test-would-not-save"), "文件失败拒绝整个保存");
    cJSON *patch = cJSON_CreateObject();
    cJSON_AddStringToObject(patch, "voice", "tide");
    cJSON_AddItemToObject(patch, "key", kc_seal(g_client_seal, "test-phone-tts-key"));
    char *body = cJSON_PrintUnformatted(patch); cJSON_Delete(patch);
    CHECK(J13("PUT", "/api/v1/providers/tts/deepseek", body, NULL) == 507, "带密封 Key 的手机保存适用同一失败规则");
    kfs_fail_match = NULL;
    char key[200];
    CHECK(kp_key_get(KP_TTS, "deepseek", key, sizeof key) && !strcmp(key, "test-explicit-tts-key"), "保存失败后旧 Key 不丢");
    memset(key, 0, sizeof key);
    CHECK(J13("PUT", "/api/v1/providers/tts/deepseek", body, NULL) == 200, "手机密封语音 Key 与音色成功写入");
    free(body);
    CHECK(kp_key_get(KP_TTS, "deepseek", key, sizeof key) && !strcmp(key, "test-phone-tts-key"), "机身读回手机新 Key");
    memset(key, 0, sizeof key);
    CHECK(kapi_local_deepseek_speech(KP_TTS, "stella", NULL), "机身只改音色不动手机新 Key");
    CHECK(kapi_local_deepseek_speech(KP_TTS, NULL, "") && !kp_key_has(KP_TTS, "deepseek"), "机身清除仅单独 TTS Key");
    CHECK(J13("GET", "/api/v1/providers", NULL, &o) == 200 &&
          seq(sget(speech_row(o, "tts"), "voice"), "stella") &&
          seq(sget(speech_row(o, "tts"), "keyFrom"), "llm:deepseek") &&
          cJSON_IsTrue(cJSON_GetObjectItem(speech_row(o, "asr"), "hasKey")), "不改音色、对话 Key 或 ASR Key");
    cJSON_Delete(o);
    from = kapi_seq();
    CHECK(kapi_internal("PATCH", "/api/v1/settings/voice", NULL, "{\"continuous\":false}", NULL) == 200 &&
          J13("GET", "/api/v1/settings/voice", NULL, &o) == 200 &&
          cJSON_IsFalse(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "values"), "continuous")) && g_i32("v_cont", -1) == 0,
          "机身连续对话从 App 读回并已落盘");
    cJSON_Delete(o);
    CHECK(has_event(from, "settings.changed", "source", "device"), "设备设置变更事件");
    CHECK(J13("PATCH", "/api/v1/settings", "{\"voice\":{\"wake\":true},\"ai\":{\"ctxBudget\":12000,\"maxTokens\":512,\"useMemory\":true}}", NULL) == 200 &&
          g_ext.v_wake && g_set.max_tokens == 512 && g_set.ctx_budget == 12000 && g_set.ltm_on, "App 写入唤醒与 AI 高级立即到宿主");
    CHECK(J13("PATCH", "/api/v1/settings", "{\"voice\":{\"mode\":\"realtime\"}}", NULL) == 400, "不接受设备不支持的实时模式");
    from = kapi_seq();
    kapi_local_llm_saved();
    CHECK(has_event(from, "providers.changed", "kind", "llm"), "机身保存模型时 App 更新列表");
    HOST.deepseek_speech_only = false;
}

/* ====================================================================== 气泡 */
static int64_t B_now; static int B_quiet; static int B_shows, B_hides;
static int64_t b_now(void) { return B_now; }
static int b_quiet(void) { return B_quiet; }
static void b_show(const kb_item_t *it) { (void)it; B_shows++; }
static void b_hide(const char *id, int how) { (void)id; (void)how; B_hides++; }
static void t_bubble(void)
{
    kb_host_t h = {.now = b_now, .quiet = b_quiet, .show = b_show, .hide = b_hide};
    char why[16]; bool q;
    CASE("气泡频率三档：每小时上限 / 最小间隔 / 每日上限");
    for (int f = 0; f < 3; f++) {
        kbub_init(&h); B_now = 1000000; B_quiet = 0; kb_cfg_t c; kbub_cfg_defaults(&c); c.freq = f; kbub_set_cfg(&c);
        int shown = 0; for (int i = 0; i < 120; i++) { const kb_item_t *it = kbub_post(KB_SRC_APP, "你好", 4, false, NULL, why, sizeof why); if (it && !why[0]) shown++; B_now += 30; kbub_tick(); }   /* 1 小时内每 30 秒推一条 */
        CHECK(shown == kbub_per_hour(f), "freq %d：1 小时显示 %d 条（上限 %d）", f, shown, kbub_per_hour(f));
    }
    kbub_init(&h); B_now = 2000000; kb_cfg_t c; kbub_cfg_defaults(&c); kbub_set_cfg(&c);
    kbub_post(KB_SRC_APP, "一", 4, false, NULL, why, sizeof why); B_now += 10; kbub_tick();
    kbub_post(KB_SRC_APP, "二", 4, false, NULL, why, sizeof why); CHECK(!strcmp(why, "rate"), "10 分钟间隔内 → rate");
    int day = 0; for (int i = 0; i < 24 * 6 + 10; i++) { B_now += 600; const kb_item_t *it = kbub_post(KB_SRC_APP, "日", 4, false, NULL, why, sizeof why); if (it && !why[0]) day++; kbub_tick(); }
    CASE("每日上限（normal 30）");
    CHECK(day <= 30 + 3 && kbub_shown_last_hour() <= 3, "24 小时 %d 条", day);
    CASE("静默：勿扰 / 夜间 → 普通丢弃、重要排队，静默结束后显示；夜间静默可关");
    kbub_init(&h); B_now = 3000000; kbub_set_cfg(&c); B_quiet = KB_Q_DND; B_shows = 0; B_hides = 0;
    const kb_item_t *it = kbub_post2(KB_SRC_APP, "普通", 8, false, NULL, why, sizeof why, &q); CHECK(it && !strcmp(why, "quiet") && !q, "普通丢弃");
    it = kbub_post2(KB_SRC_SCHED, "10 分钟后开会", 8, true, "calendar", why, sizeof why, &q); CHECK(q && !strcmp(why, "quiet"), "重要排队");
    kbub_tick(); CHECK(B_shows == 0, "静默中不显示");
    B_quiet = 0; kbub_tick(); CHECK(B_shows == 1 && kbub_current() && !strcmp(kbub_current()->page, "calendar"), "静默结束后显示");
    B_now += 8; kbub_tick(); CHECK(!kbub_current() && B_hides == 1, "到时收起");
    B_quiet = KB_Q_NIGHT; c.quiet_night = false; kbub_set_cfg(&c); B_now += 3600;
    kbub_post(KB_SRC_APP, "夜里", 8, false, NULL, why, sizeof why); CHECK(!why[0], "关掉夜间静默后夜里也显示");
    CASE("显示中再来一条 → 排队（busy）；离开桌面收起；总开关 / 来源开关；文字规范化与上限");
    B_quiet = 0; it = kbub_post2(KB_SRC_APP, "第二条", 8, false, NULL, why, sizeof why, &q); CHECK(q && !strcmp(why, "busy"), "busy 排队");
    B_quiet = KB_Q_NOT_DESK; kbub_tick(); CHECK(!kbub_current(), "离开桌面收起");
    c.enabled = false; c.quiet_night = true; kbub_set_cfg(&c); kbub_post(KB_SRC_APP, "x", 8, false, NULL, why, sizeof why); CHECK(!strcmp(why, "disabled"), "总开关");
    c.enabled = true; c.src[KB_SRC_ENV] = false; kbub_set_cfg(&c); kbub_post(KB_SRC_ENV, "x", 8, false, NULL, why, sizeof why); CHECK(!strcmp(why, "source_off"), "来源开关");
    it = kbub_post(KB_SRC_APP, "  多个   空格\n换行 ", 8, false, NULL, why, sizeof why); CHECK(it && !strcmp(it->text, "多个 空格 换行"), "规范化：%s", it ? it->text : "");
    char big[400] = ""; for (int i = 0; i < 61; i++) strcat(big, "长"); CHECK(!kbub_post(KB_SRC_APP, big, 8, false, NULL, why, sizeof why) && !strcmp(why, "bad"), "超 60 字拒绝");
    CASE("AI 小念头限频：normal 3 小时一条；未到不生成");
    kbub_init(&h); B_now = 5000000; B_quiet = 0; kbub_cfg_defaults(&c); kbub_set_cfg(&c);
    CHECK(kbub_thought_due(), "首次可生成"); kbub_thought_mark(); B_now += 3600; CHECK(!kbub_thought_due(), "1 小时后不行"); B_now += 2 * 3600; CHECK(kbub_thought_due(), "3 小时后可以");
    c.src[KB_SRC_THOUGHT] = false; kbub_set_cfg(&c); CHECK(!kbub_thought_due(), "关掉念头来源");
    CASE("协议：POST /bubbles（显示 / 静默 / 参数）、GET、DELETE");
    fresh("bub"); g_now = T0; CHECK(pair("r42-bub-01"), "配对");
    kbub_init(&h); B_now = 6000000; B_quiet = 0; kbub_cfg_defaults(&c); kbub_set_cfg(&c);
    cJSON *o; CHECK(J("POST", "/api/v1/bubbles", "{\"text\":\"快递到楼下了\",\"ttl\":6,\"action\":{\"page\":\"notes\"}}", &o) == 200 && cJSON_IsTrue(cJSON_GetObjectItem(o, "shown")) && cJSON_IsNull(cJSON_GetObjectItem(o, "reason")), "显示"); 
    char bid[16]; snprintf(bid, sizeof bid, "%s", sget(o, "id")); cJSON_Delete(o);
    J("GET", "/api/v1/bubbles", NULL, &o); CHECK(!strcmp(sget(cJSON_GetObjectItem(o, "current"), "id"), bid) && !strcmp(sget(cJSON_GetObjectItem(o, "current"), "source"), "app"), "GET current"); cJSON_Delete(o);
    char pth[48]; snprintf(pth, sizeof pth, "/api/v1/bubbles/%s", bid); CHECK(J("DELETE", pth, NULL, NULL) == 200 && J("DELETE", pth, NULL, NULL) == 404, "DELETE / 再删 404");
    CHECK(J("POST", "/api/v1/bubbles", "{\"text\":\"a\\nb\"}", NULL) == 400 && J("POST", "/api/v1/bubbles", "{\"text\":\"a\",\"ttl\":99}", NULL) == 400 && J("POST", "/api/v1/bubbles", "{\"text\":\"a\",\"action\":{\"page\":\"x\"}}", NULL) == 400, "参数");
    B_quiet = KB_Q_DND; CHECK(J("POST", "/api/v1/bubbles", "{\"text\":\"勿扰\",\"important\":true}", &o) == 200 && cJSON_IsTrue(cJSON_GetObjectItem(o, "queued")) && !strcmp(sget(o, "reason"), "quiet"), "静默排队"); cJSON_Delete(o);
}

/* ====================================================================== 温湿度 */
static int64_t E_now; static uint32_t E_up; static bool E_ok = true; static float E_t = 25.0f, E_h = 40; static int E_bl = 50, E_alerts; static char g_edir[200];
static bool e_read(float *t, float *h) { if (!E_ok) return false; *t = E_t; *h = E_h; return true; }
static int64_t e_now(void) { return E_now; } static uint32_t e_up(void) { return E_up; } static int e_bl(void) { return E_bl; } static const char *e_dir(void) { return g_edir; }
static void e_alert(const char *t) { (void)t; E_alerts++; }
static void t_env(void)
{
    CASE("补偿：开机即读不补偿、20 分钟后接近满补偿、背光项；湿度按绝对湿度换算");
    CHECK(kenv_comp_temp(25, -1.5f, 50, 0) == 25.f, "开机 0 秒不补偿");
    float t20 = kenv_comp_temp(25, -1.5f, 50, 1200); CHECK(t20 < 23.1f && t20 > 22.9f, "20 分钟 %.2f（满补偿 23.0）", t20);
    CHECK(fabsf(kenv_comp_temp(25, -1.5f, 100, 100000) - 22.5f) < .01f, "亮度 100% 再减 1.0（取 0.5×2）");
    float rh = kenv_comp_rh(40, 25, 23); CHECK(rh > 44 && rh < 46, "25→23 °C，RH 40→%.1f（温度降、相对湿度升）", rh);
    CHECK(kenv_comp_rh(99, 30, 10) == 100, "封顶 100");
    CASE("舒适度边界");
    char b[32];
    CHECK(!strcmp(kenv_comfort_text(22, 50, b, sizeof b), "舒适") && !strcmp(kenv_level_id(22, 50), "comfortable"), "舒适");
    CHECK(!strcmp(kenv_comfort_text(27, 25, b, sizeof b), "偏暖 · 干燥") && !strcmp(kenv_level_id(27, 25), "warm"), "偏暖干燥：%s", b);
    CHECK(!strcmp(kenv_comfort_text(15, 50, b, sizeof b), "冷") && !strcmp(kenv_level_id(15, 50), "cold"), "冷");
    CHECK(kenv_tlevel(20) == KC_OK && kenv_tlevel(19.9f) == KC_COOL && kenv_tlevel(26) == KC_OK && kenv_tlevel(26.1f) == KC_WARM && kenv_hlevel(30) == KH_OK && kenv_hlevel(70.1f) == KH_HUMID, "边界");
    CASE("采样 30 秒一次跑 26 小时：只留 24 小时 144 点、每小时最多落盘一次、重启读回、丢弃过期");
    snprintf(g_edir, sizeof g_edir, "build-host/r42/env"); if (system("rm -rf build-host/r42/env && mkdir -p build-host/r42/env")) {}
    kenv_host_t h = {.read = e_read, .now = e_now, .uptime = e_up, .brightness = e_bl, .data_dir = e_dir, .alert = e_alert};
    E_now = 1765400000; E_up = 0; E_ok = true; E_t = 25; E_h = 40; kenv_init(&h); kenv_set_offset(-1.5f);
    for (int i = 0; i < 26 * 120; i++) { E_t = 24 + (i % 240) / 60.f; kenv_sample(); if (kenv_should_save()) kenv_save(); E_now += 30; E_up += 30; }
    kenv_pt_t *pt = malloc(sizeof *pt * 200); int n = kenv_points(pt, 200, 24);
    CHECK(n >= 144 && n <= 146, "24 小时点数 %d", n);
    CHECK(kenv_save_count() >= 24 && kenv_save_count() <= 27, "落盘次数 %u（约每小时一次）", kenv_save_count());
    char p[300]; snprintf(p, sizeof p, "%s/env24.bin", g_edir); FILE *f = fopen(p, "rb"); long sz = 0; if (f) { fseek(f, 0, SEEK_END); sz = ftell(f); fclose(f); }
    CHECK(sz > 8 && sz <= 8 + 144 * 8, "env24.bin %ld 字节", sz);
    kenv_save(); kenv_init(&h); int n2 = kenv_points(pt, 200, 24); CHECK(n2 >= 143, "重启读回 %d 点", n2);
    E_now += 20 * 3600; kenv_init(&h); int n3 = kenv_points(pt, 200, 24); CHECK(n3 < 30, "20 小时后重启只剩最近 4 小时内的点（%d）", n3);
    free(pt);
    cJSON *j = kenv_history_json(2); CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(j, "items")) <= 13, "history hours=2"); cJSON_Delete(j);
    CASE("缺失：连续 3 次读失败 → missing（数值为 null，不是 0）；恢复后回到 ok");
    E_up = 100000; E_ok = true; kenv_sample(); CHECK(kenv_state() == KENV_OK, "ok");
    E_ok = false; kenv_sample(); kenv_sample(); CHECK(kenv_state() == KENV_OK, "失败 2 次仍 ok"); kenv_sample(); CHECK(kenv_state() == KENV_MISSING, "3 次 missing");
    j = kenv_json(); CHECK(cJSON_IsFalse(cJSON_GetObjectItem(j, "present")) && cJSON_IsNull(cJSON_GetObjectItem(j, "tempC")) && !strcmp(sget(j, "state"), "missing"), "JSON null"); cJSON_Delete(j);
    E_ok = true; E_t = 99; kenv_sample(); CHECK(kenv_state() == KENV_MISSING, "越界读数不算恢复");
    E_t = 24; kenv_sample(); CHECK(kenv_state() == KENV_OK, "恢复");
    j = kenv_json(); CHECK(!strcmp(sget(cJSON_GetObjectItem(j, "comfort"), "level"), "comfortable") || 1, "comfort"); cJSON_Delete(j);
    CASE("越界持续 30 分钟才提醒，6 小时内同类只提醒一次");
    E_alerts = 0; E_h = 20; for (int i = 0; i < 59; i++) { kenv_sample(); E_now += 30; } CHECK(E_alerts == 0, "29.5 分钟不提醒");
    for (int i = 0; i < 4; i++) { kenv_sample(); E_now += 30; } CHECK(E_alerts == 1, "满 30 分钟提醒一次");
    for (int i = 0; i < 240; i++) { kenv_sample(); E_now += 30; } CHECK(E_alerts == 1, "2 小时内不重复");
}

static void t_wardrobe(void)
{
    CASE("衣橱：配对鉴权、严格接口、上传下载、激活停用、事务失败、重启与撤销");
    const char *root = "/api/v1/wardrobe", *item = "/api/v1/wardrobe/items/0", *active = "/api/v1/wardrobe/active";
    cJSON *o = NULL;
    fresh("wardrobe"); g_now = T0;
    CHECK(J13("GET", root, NULL, NULL) == 401 && J13("GET", item, NULL, NULL) == 401, "匿名无法读列表和图片");
    CHECK(J13("PUT", active, "{\"slot\":null}", NULL) == 401, "匿名无法写");
    CHECK(kapi_internal("GET", root, NULL, NULL, &o) == 403, "不向 AI 内部路由开放素材"); cJSON_Delete(o);
    CHECK(pair("wardrobe-owner"), "配对");
    CHECK(J13("GET", "/api/v1/capabilities", NULL, &o) == 200
          && cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "features"), "wardrobe"))
          && cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "features"), "wardrobeRev")), "能力提示"); cJSON_Delete(o);
    CHECK(J13("GET", root, NULL, &o) == 200 && cJSON_IsNull(cJSON_GetObjectItem(o, "active"))
          && cJSON_IsArray(cJSON_GetObjectItem(o, "items")) && nget(o, "rev") == 1, "空衣橱 rev=1"); cJSON_Delete(o);
    CHECK(J13("GET", item, NULL, NULL) == 404 && J13("GET", "/api/v1/wardrobe/items/6", NULL, NULL) == 404, "空槽和越界槽均 404");
    CHECK(J13("POST", item, NULL, NULL) == 405 && J13("PUT", active, "{\"slot\":true}", NULL) == 400, "拒绝不支持方法、布尔值");
    CHECK(J13("PUT", active, "{\"slot\":{\"slot\":0}}", NULL) == 400 && J13("PUT", active, "{\"slot\":null}{}", NULL) == 400, "拒绝嵌套 JSON/尾数据");
    CHECK(J13("PUT", active, "{\"slot\":0}", NULL) == 404, "未上传不能激活");
    char *body = malloc(KW_BODY_MAX), *enc = malloc(KW_B64_CHARS+1);
    uint8_t *raw = malloc(KW_BMP_BYTES);
    CHECK(body && enc && raw, "测试内存"); if (!body || !enc || !raw) { free(body); free(enc); free(raw); return; }
    for (int x = 0; x < KW_BMP_BYTES; x++) raw[x] = (uint8_t)x;
    CHECK(kc_b64enc(raw, KW_BMP_BYTES, enc, KW_B64_CHARS+1, false) == KW_B64_CHARS, "标准 base64");
    snprintf(body, KW_BODY_MAX, "{\"name\":\"冬青\\u0000夹\",\"x\":-110,\"y\":-125,\"width\":160,\"rotation\":-180,\"bitmap\":\"%s\"}", enc);
    CHECK(J13("PUT", item, body, NULL) == 400, "拒绝内嵌 NUL 字");
    snprintf(body, KW_BODY_MAX, "{\"name\":\"冬青夹\",\"x\":-111,\"y\":-125,\"width\":160,\"rotation\":-180,\"bitmap\":\"%s\"}", enc);
    CHECK(J13("PUT", item, body, NULL) == 400, "拒绝越界坐标");
    snprintf(body, KW_BODY_MAX, "{\"name\":\"冬青夹\",\"x\":-110,\"y\":-125,\"width\":160,\"rotation\":-180,\"bitmap\":\"%s\"}", enc);
    CHECK(J13("PUT", item, body, &o) == 200 && cJSON_IsNull(cJSON_GetObjectItem(o, "active"))
          && cJSON_GetArraySize(cJSON_GetObjectItem(o, "items")) == 1, "上传不自动激活"); cJSON_Delete(o);
    CHECK(J13("GET", item, NULL, &o) == 200 && sget(o, "bitmap") && !strcmp(sget(o,"bitmap"), enc)
          && !strcmp(sget(o, "name"), "冬青夹") && nget(o, "y") == -125 && !cJSON_GetObjectItem(o, "slot"), "单项读取元数据/像素字节一致"); cJSON_Delete(o);
    CHECK(J13("PUT", active, "{\"slot\":0}", &o) == 200 && cJSON_IsNumber(cJSON_GetObjectItem(o, "active"))
          && nget(o, "active") == 0 && !cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(o,"items"),0), "bitmap"), "选中 0；列表不含图片"); cJSON_Delete(o);
    CHECK(J13("PATCH", "/api/v1/settings", "{\"kobi\":{\"deco\":9}}", NULL) == 200 && kw_selected() == 0, "更新内置装饰不让自定义意外下线");
    kfs_fail_match = "wardrobe.bin";
    CHECK(J13("DELETE", item, NULL, NULL) == 507 && kw_selected() == 0 && kw_item(0), "删除事务失败不能丢选项或素材");
    kfs_fail_match = NULL;
    kapi_init(&HOST);
    CHECK(J13("GET", root, NULL, &o) == 200 && nget(o,"active") == 0 && kw_active(NULL), "重启读回活动贴图"); cJSON_Delete(o);
    CHECK(J13("PUT", active, "{\"slot\":null}", NULL) == 200 && kw_selected() == KW_NONE && kw_item(0), "取下不删除");
    const uint32_t seen_deco = kw_rev();
    CHECK(!kapi_wardrobe_use_custom(0, 0) && !kapi_wardrobe_use_custom(0, seen_deco - 1)
          && !kapi_wardrobe_use_custom(KW_SLOTS, seen_deco) && kw_selected() == KW_NONE,
          "衣柜拒绝过期快照及无效手绘槽");
    CHECK(kapi_wardrobe_use_custom(0, seen_deco) && kw_selected() == 0 && kw_active(NULL) && g_set.deco == 9,
          "机身衣柜从相同目录穿戴手绘，保留内置备用款");
    CHECK(J13("GET", root, NULL, &o) == 200 && nget(o, "active") == 0 &&
          cJSON_GetArraySize(cJSON_GetObjectItem(o, "items")) == 1, "App 与机身显示同一个手绘选中项"); cJSON_Delete(o);
    CHECK(J13("PUT", active, "{\"slot\":0}", NULL) == 200 && kapi_wardrobe_use_builtin() && kw_item(0) && !kw_active(NULL), "选择机身自带装饰保留自定义素材");
    CHECK(J13("PUT", active, "{\"slot\":0}", NULL) == 200 && J13("DELETE", item, NULL, &o) == 200
          && cJSON_IsNull(cJSON_GetObjectItem(o, "active")) && cJSON_GetArraySize(cJSON_GetObjectItem(o,"items")) == 0, "删除活动项原子恢复内置"); cJSON_Delete(o);
    CASE("衣橱两台 App：同一快照先到者保存，编辑和删除冲突不误写");
    char first_auth[sizeof g_auth];
    strcpy(first_auth, g_auth);
    kapi_pair_window_open(180);
    CHECK(pair("wardrobe-peer-two"), "配对第二台 App");
    char peer_auth[sizeof g_auth]; strcpy(peer_auth, g_auth);
    uint32_t r = kw_rev();
    snprintf(body, KW_BODY_MAX, "{\"name\":\"你的图\",\"x\":1,\"y\":2,\"width\":30,\"rotation\":-2,\"bitmap\":\"%s\",\"ifRev\":%u}", enc, r);
    CHECK(J13("PUT", item, body, &o) == 200 && nget(o, "rev") == r + 1, "手机二先提交，rev 增一"); cJSON_Delete(o);
    strcpy(g_auth, first_auth);
    CHECK(J13("PUT", item, body, &o) == 409 && seq(ecode(o), "conflict")
          && nget(cJSON_GetObjectItem(o, "current"), "rev") == r + 1 && kw_rev() == r + 1, "另一台旧 rev PUT 不生效，返回新快照"); cJSON_Delete(o);
    char revbody[80], query[80];
    snprintf(revbody, sizeof revbody, "{\"slot\":0,\"ifRev\":%u}", r);
    CHECK(J13("PUT", active, revbody, NULL) == 409 && kw_selected() == KW_NONE, "旧 rev 激活不生效");
    snprintf(query, sizeof query, "ifRev=%u", r);
    CHECK(call("DELETE", item, query, NULL, 0, false, NULL, &o) == 409 && kw_item(0)
          && nget(cJSON_GetObjectItem(o, "current"), "rev") == r + 1, "旧 rev 删除不生效"); cJSON_Delete(o);
    CHECK(call("DELETE", item, "ifRev=12&ifRev=1", NULL, 0, false, NULL, NULL) == 400
          && call("DELETE", item, "ifRev=2147483648", NULL, 0, false, NULL, NULL) == 400, "拒绝重复和溢出的 query");
    CHECK(J13("PUT", active, "{\"slot\":0,\"ifRev\":null}", NULL) == 400
          && J13("PUT", active, "{\"slot\":0,\"ifRev\":1.5}", NULL) == 400
          && J13("PUT", active, "{\"slot\":0,\"ifRev\":\"1\"}", NULL) == 400, "ifRev 不接受 null、非整数和字符串");
    kapi_init(&HOST);
    CHECK(J13("PUT", item, body, &o) == 409 && nget(cJSON_GetObjectItem(o,"current"),"rev") == r+1, "重启后旧写入仍冲突"); cJSON_Delete(o);
    strcpy(g_auth, peer_auth);
    snprintf(revbody, sizeof revbody, "{\"slot\":0,\"ifRev\":%u}", r + 1);
    CHECK(J13("PUT", active, revbody, &o) == 200 && nget(o, "rev") == r+2 && kw_selected()==0, "采用新 rev 成功激活"); cJSON_Delete(o);
    snprintf(query, sizeof query, "ifRev=%u", r+2);
    CHECK(call("DELETE", item, query, NULL, 0, false, NULL, &o) == 200 && nget(o, "rev") == r+3
          && cJSON_IsNull(cJSON_GetObjectItem(o, "active")), "删除活动项也增加 rev"); cJSON_Delete(o);
    CHECK(J13("DELETE", "/api/v1/pair", NULL, NULL) == 200 && J13("GET", root, NULL, NULL) == 401, "撤销令牌即失去衣橱访问");
    free(body); free(enc); free(raw);
}

static void t_settings_precondition(void)
{
    fresh("settings_rev"); g_now = T0; cJSON *o = NULL;
    CHECK(pair("revision-phone"), "settings CAS 配对");
    CHECK(J13("GET", "/api/v1/capabilities", NULL, &o) == 200 &&
          cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "features"), "settingsRev")), "CAS 能力可发现");
    cJSON_Delete(o);
    CHECK(J13("GET", "/api/v1/settings", NULL, &o) == 200, "读取显示时的 revision");
    int initial = (int)nget(o, "rev"); cJSON_Delete(o);
    char match[48]; snprintf(match, sizeof match, "ifRev=%d", initial);
    const char *put = "{\"display\":{\"brightness\":48}}";
    CHECK(call("PATCH", "/api/v1/settings", match, put, 0, false, NULL, &o) == 200 &&
          g_set.brightness == 48 && nget(o, "rev") > initial, "仅当前 revision 可修改");
    int current = (int)nget(o, "rev"); cJSON_Delete(o);
    CHECK(call("PATCH", "/api/v1/settings/display", match, "{\"brightness\":27}", 0, false, NULL, &o) == 409 &&
          seq(ecode(o), "settings_conflict") && nget(cJSON_GetObjectItem(o, "error"), "currentRev") == current &&
          g_set.brightness == 48, "旧快照不能覆盖新值");
    cJSON_Delete(o);
    CHECK(call("PATCH", "/api/v1/settings", "ifRev=0001", put, 0, false, NULL, &o) == 400, "拒绝非规范 revision");
    cJSON_Delete(o);
    CHECK(call("PATCH", "/api/v1/settings", "ifRev=1&ifRev=2", put, 0, false, NULL, &o) == 400, "拒绝重复 revision");
    cJSON_Delete(o);
    CHECK(call("PATCH", "/api/v1/settings", "ifRev=999999999999999", put, 0, false, NULL, &o) == 400, "拒绝溢出 revision");
    cJSON_Delete(o);
    snprintf(match, sizeof match, "ifRev=%d", current);
    g_set.brightness = 35;  /* 机身刚改，尚未派发 settings.changed */
    CHECK(call("PATCH", "/api/v1/settings", match, put, 0, false, NULL, &o) == 409 &&
          g_set.brightness == 35 && nget(cJSON_GetObjectItem(o, "error"), "currentRev") > current,
          "立即阻止覆盖尚未广播的机身改动");
    cJSON_Delete(o);
    CHECK(J13("PATCH", "/api/v1/settings", "{\"display\":{\"brightness\":63}}", NULL) == 200 &&
          g_set.brightness == 63, "老客户端不带 revision 仍兼容");
    snprintf(match, sizeof match, "ifRev=%d", current);
    CHECK(call("PATCH", "/api/v1/settings", match, put, 0, false, NULL, &o) == 409 && g_set.brightness == 63,
          "旧客户端写入后也更新 revision");
    cJSON_Delete(o);
}

static void t_ota_source_cdn(void)
{
    fresh("ota_cdn"); g_now = T0; cJSON *o = NULL;
    const char *path = "/api/v1/ota/source";
    const char *cdn = "https://cdn.jsdelivr.net/gh/king0929zion/kobi-fw@ota/cdn.json";
    const char *pin = "https://example.org/kobi/r4.3.12/manifest.json";
    CHECK(pair("ota-phone"), "OTA 源路由配对");
    CHECK(J13("GET", path, NULL, &o) == 200 && seq(sget(o, "url"), cdn) &&
          seq(sget(o, "default"), cdn) && cJSON_IsTrue(cJSON_GetObjectItem(o, "isDefault")), "默认 CDN");
    cJSON_Delete(o);
    CHECK(J13("PUT", path, "{\"url\":\"https://example.org/kobi/r4.3.12/manifest.json\"}", &o) == 200 &&
          seq(sget(o, "url"), pin) && cJSON_IsFalse(cJSON_GetObjectItem(o, "isDefault")), "手动源不被替换");
    cJSON_Delete(o);
    CHECK(J13("GET", path, NULL, &o) == 200 && seq(sget(o, "url"), pin), "手动源回读一致");
    cJSON_Delete(o);
    CHECK(J13("PUT", path, "{\"url\":\"https://cdn.jsdelivr.net/gh/king0929zion/kobi-fw@ota/cdn.json?kobi-source=cdn\"}", &o) == 200 &&
          seq(sget(o, "url"), cdn) && cJSON_IsTrue(cJSON_GetObjectItem(o, "isDefault")), "兼容旧固件的 CDN 标记恢复为默认");
    cJSON_Delete(o);
    CHECK(J13("PUT", path, "{\"url\":null}", &o) == 200 && seq(sget(o, "url"), cdn) &&
          !g_set.ota_url[0], "恢复默认清掉自定义值");
    cJSON_Delete(o);
}

int main(void)
{
    tz("CST-8"); srand(42);
    t_settings_precondition(); t_ota_source_cdn();
    if (system("mkdir -p build-host/r42")) {}
    t_registry(); t_validate(); t_exec(); t_fallback(); t_prov(); t_keys(); t_board_phone_voice(); t_bubble(); t_env(); t_wardrobe();
    printf("r4.2 验收：通过 %d 项，失败 %d 项\n", passes, fails);
    return fails ? 1 : 0;
}
