/* r4.3 主机验收（协议 1.3）：进程内驱动真实 kapi.c（可控时钟），假宿主提供会话、转储、电源与情绪。构建：tests/run_tests.sh */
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
static void f_info(cJSON *o) { cJSON_AddStringToObject(o, "sn", "KB-R43T01"); }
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
static int call(const char *m, const char *p, const char *q, const char *body, size_t blen, bool v11, const char *confirm, cJSON **out)
{
    kapi_req_t rq = {m, p, q, body, body ? (blen ? blen : strlen(body)) : 0, g_auth[0] ? g_auth : NULL, confirm, v11 ? "1.1" : NULL};
    kapi_resp_t rs = {0}; kapi_handle(&rq, &rs);
    if (out) *out = rs.body && rs.len ? cJSON_ParseWithLength(rs.body, rs.len) : NULL;
    free(rs.body); return rs.status;
}
static int J(const char *m, const char *p, const char *body, cJSON **out) { return call(m, p, NULL, body, 0, false, NULL, out); }
static int J11(const char *m, const char *p, const char *body, cJSON **out) { return call(m, p, NULL, body, 0, true, NULL, out); }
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
    snprintf(g_dir, sizeof g_dir, "build-host/r43/%s", tag); char cmd[400]; snprintf(cmd, sizeof cmd, "rm -rf %s && mkdir -p %s/chats", g_dir, g_dir); if (system(cmd)) {}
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
    cJSON *t = cJSON_Parse(in); free(in); snprintf(g_auth, sizeof g_auth, "Bearer %s", sget(t, "token")); cJSON_Delete(t);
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
#include "kprov.h"
#include "kbub.h"
#include "kenv.h"


/* ---------------- r4.3 宿主假件 ---------------- */
static chatlog_t g_cl; static uint32_t g_open;
static chatlog_t *f_chatlog(void) { return &g_cl; }
static uint32_t f_open(void) { return g_open; }
static uint8_t g_cd[2048]; static size_t g_cdn; static bool g_cd_on; static int g_cd_erased; static const char *g_cd_state = "ok";
static void f_coredump(cJSON *o)
{
    cJSON_AddBoolToObject(o, "present", g_cd_on); if (!g_cd_on) return;
    cJSON_AddStringToObject(o, "reason", "panic"); cJSON_AddStringToObject(o, "state", g_cd_state); cJSON_AddNumberToObject(o, "size", (double)g_cdn);
    cJSON_AddNumberToObject(o, "at", 1765462800); cJSON_AddStringToObject(o, "fw", "r4.3"); cJSON_AddStringToObject(o, "elfSha256", "9f3c00000000000000000000000000aa");
    cJSON *s = cJSON_AddObjectToObject(o, "summary"); cJSON_AddStringToObject(s, "task", "lvgl"); cJSON_AddStringToObject(s, "pc", "0x4200abcd");
}
uint32_t crc32_buf(uint32_t crc, const void *d, size_t n);
static bool f_cdraw(uint8_t **b, size_t *n) { if (!g_cd_on) return false; *b = malloc(g_cdn); memcpy(*b, g_cd, g_cdn); *n = g_cdn; return true; }
static void f_cderase(void) { g_cd_on = false; g_cd_erased++; }
static int f_secrets(char **o, int max) { int k = 0; if (max > 0) o[k++] = strdup("sk-live-0123456789abcdef"); if (max > 1) o[k++] = strdup("wifi-pass-xyz"); return k; }
static void f_power(cJSON *o) { cJSON_AddStringToObject(o, "state", "night"); cJSON_AddNumberToObject(o, "backlight", 3); cJSON_AddNumberToObject(o, "since", 1); }
static void f_mood(cJSON *o) { cJSON_AddBoolToObject(o, "enabled", true); cJSON_AddStringToObject(o, "state", "bored"); cJSON_AddStringToObject(o, "expression", "blase"); cJSON_AddNumberToObject(o, "since", 1); cJSON_AddStringToObject(o, "cause", "idle"); }
static int g_chats_changed;
static void f_changed(const char *w) { if (w && !strcmp(w, "chats")) g_chats_changed++; }

static char g_xh[400];
static int P(const char *proto, const char *m, const char *p, const char *q, const char *body, const char *confirm, cJSON **out, char **raw, size_t *rawn)
{
    kapi_req_t rq = {m, p, q, body, body ? strlen(body) : 0, g_auth[0] ? g_auth : NULL, confirm, proto};
    kapi_resp_t rs; memset(&rs, 0, sizeof rs); kapi_handle(&rq, &rs);
    snprintf(g_xh, sizeof g_xh, "%s", rs.xh);
    if (out) *out = rs.body && rs.len && rs.ctype && strstr(rs.ctype, "json") ? cJSON_ParseWithLength(rs.body, rs.len) : NULL;
    if (raw) { *raw = rs.body; if (rawn) *rawn = rs.len; } else free(rs.body);
    return rs.status;
}
#define G13(p, o) P("1.3", "GET", p, NULL, NULL, NULL, o, NULL, NULL)
static void mk_chats(void)
{
    cl_free(&g_cl); cl_init(&g_cl);
    for (int k = 0; k < 3; k++) {
        cl_session_t *s = cl_new_session(&g_cl, 1765400000 + k * 100);
        for (int i = 0; i < 8; i++) { char t[64]; snprintf(t, sizeof t, i & 1 ? "回答%d-%d Kobi" : "问题%d-%d 你好 ESP32", k, i); cl_add(s, i & 1, t, 1765400000 + k * 100 + i); }
        s->ts = 1765400000 + k * 100 + 50;
        cl_store_save_sess(&g_cl, s, g_dir);
    }
}

static void t_version_settings(void)
{
    CASE("1.3：版本与设置可见性（1.3 见 power 组与新字段；1.2 / 1.1 / 无 看不到）");
    fresh("ver"); g_now = T0; CHECK(pair("r43-ver-01"), "配对"); cJSON *o;
    J("GET", "/api/v1/hello", NULL, &o); CHECK(nget(o, "protoMinor") == 3 && seq(sget(o, "fw"), KOBI_FW_VERSION), "hello"); cJSON_Delete(o);
    G13("/api/v1/settings", &o); cJSON *st = cJSON_GetObjectItem(o, "settings");
    CHECK(cJSON_GetObjectItem(st, "power") && nget(cJSON_GetObjectItem(st, "power"), "dimAfterMin") == 0 && cJSON_IsFalse(cJSON_GetObjectItem(cJSON_GetObjectItem(st, "power"), "nightMode")), "1.3 power 组默认值");
    CHECK(seq(sget(cJSON_GetObjectItem(st, "kobi"), "speechStyle"), "natural") && seq(sget(cJSON_GetObjectItem(st, "kobi"), "callUser"), "") && cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(st, "kobi"), "mood")), "kobi 新字段");
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(st, "bubble"), "srcMood")) && nget(cJSON_GetObjectItem(st, "ai"), "memoryTopK") == 6 && cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(st, "memory"), "saveChats")), "bubble/ai/memory 新字段");
    cJSON_Delete(o);
    P("1.2", "GET", "/api/v1/settings", NULL, NULL, NULL, &o, NULL, NULL); st = cJSON_GetObjectItem(o, "settings");
    CHECK(!cJSON_GetObjectItem(st, "power") && !cJSON_GetObjectItem(cJSON_GetObjectItem(st, "kobi"), "callUser") && !cJSON_GetObjectItem(cJSON_GetObjectItem(st, "bubble"), "srcMood") && cJSON_GetObjectItem(st, "bubble"), "1.2 视图与 r4.2 相同");
    cJSON_Delete(o);
    P("1.1", "GET", "/api/v1/settings", NULL, NULL, NULL, &o, NULL, NULL); st = cJSON_GetObjectItem(o, "settings");
    CHECK(!cJSON_GetObjectItem(st, "power") && !cJSON_GetObjectItem(st, "bubble") && !cJSON_GetObjectItem(cJSON_GetObjectItem(st, "ai"), "autoSummary"), "1.1 视图"); cJSON_Delete(o);
    CHECK(P("1.2", "PATCH", "/api/v1/settings", NULL, "{\"power\":{\"nightMode\":true}}", NULL, &o, NULL, NULL) == 400, "1.2 客户端改 power → 400"); cJSON_Delete(o);
    CHECK(P("1.2", "PATCH", "/api/v1/settings", NULL, "{\"kobi\":{\"callUser\":\"皇上\"}}", NULL, &o, NULL, NULL) == 400, "1.2 客户端改 callUser → 400"); cJSON_Delete(o);
    uint32_t s0 = kapi_seq();
    CHECK(P("1.3", "PATCH", "/api/v1/settings", NULL, "{\"power\":{\"nightMode\":true,\"nightLevel\":2,\"dimAfterMin\":5},\"kobi\":{\"callUser\":\" 皇上 \",\"speechStyle\":\"classical\"}}", NULL, &o, NULL, NULL) == 200, "1.3 PATCH"); cJSON_Delete(o);
    CHECK(g_ext.night_mode && g_ext.night_level == 2 && g_ext.dim_after_min == 5 && seq(g_ext.call_user, "皇上") && g_ext.speech_style == 4, "已写入 ext（称呼去空白）[%s]", g_ext.call_user);
    CHECK(has_event(s0, "settings.changed", NULL, NULL), "settings.changed");
    kapi_ext_t x2; kapi_ext_load(&x2, &KVB); CHECK(x2.night_mode && seq(x2.call_user, "皇上") && x2.speech_style == 4 && x2.night_level == 2, "NVS 往返");
    CHECK(P("1.3", "PATCH", "/api/v1/settings", NULL, "{\"kobi\":{\"callUser\":\"{x}\"}}", NULL, &o, NULL, NULL) == 400 && seq(ecode(o), "bad_value"), "称呼含花括号拒绝"); cJSON_Delete(o);
    CHECK(P("1.3", "PATCH", "/api/v1/settings", NULL, "{\"power\":{\"dimAfterMin\":3}}", NULL, &o, NULL, NULL) == 400, "dimAfterMin 只能 0/1/2/5/10"); cJSON_Delete(o);
    CHECK(P("1.3", "PATCH", "/api/v1/settings", NULL, "{\"power\":{\"nightLevel\":11}}", NULL, &o, NULL, NULL) == 400, "nightLevel 1..10"); cJSON_Delete(o);
    CHECK(P("1.3", "PATCH", "/api/v1/settings", NULL, "{\"kobi\":{\"moodLevel\":\"wild\"}}", NULL, &o, NULL, NULL) == 400, "moodLevel 枚举"); cJSON_Delete(o);

    CASE("1.3：capabilities（features / limits / enums）只给 1.3 客户端");
    G13("/api/v1/capabilities", &o);
    cJSON *ft = cJSON_GetObjectItem(o, "features"), *lm = cJSON_GetObjectItem(o, "limits"), *en = cJSON_GetObjectItem(o, "enums");
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(ft, "power")) && cJSON_IsTrue(cJSON_GetObjectItem(ft, "persona")) && cJSON_IsTrue(cJSON_GetObjectItem(ft, "chats")) && cJSON_IsTrue(cJSON_GetObjectItem(ft, "mood")) && cJSON_IsTrue(cJSON_GetObjectItem(ft, "coredumpUpload")), "features");
    CHECK(nget(lm, "chatSessions") == 24 && nget(lm, "chatBytes") == 1572864 && nget(lm, "summaryMaxChars") == 400, "limits");
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(en, "kobi.speechStyle")) == 5 && cJSON_GetArraySize(cJSON_GetObjectItem(en, "power.dimAfterMin")) == 5, "enums");
    cJSON_Delete(o);
    P("1.2", "GET", "/api/v1/capabilities", NULL, NULL, NULL, &o, NULL, NULL);
    CHECK(!cJSON_GetObjectItem(cJSON_GetObjectItem(o, "features"), "power") && !cJSON_GetObjectItem(cJSON_GetObjectItem(o, "limits"), "chatSessions") && !cJSON_GetObjectItem(cJSON_GetObjectItem(o, "enums"), "kobi.speechStyle"), "1.2 看不到");
    cJSON_Delete(o);

    CASE("1.3：人设预览与夜间判定");
    G13("/api/v1/persona/preview", &o);
    CHECK(sget(o, "text") && strstr(sget(o, "text"), "称呼用户为「皇上」") && strstr(sget(o, "text"), "宫廷") && nget(o, "chars") > 20, "preview");
    cJSON_Delete(o);
    g_now = T0 + 12 * 3600 + 1800 - (g_bump % 86400);   /* 北京时间约 00:30 */
    CHECK(kapi_night_window() && kapi_night_now(), "只开 nightMode：夜间静默成立（r4.3 修正）");
    g_ext.night_mode = false; CHECK(kapi_night_window() && !kapi_night_now(), "都关：时段内也不算夜间");
    g_now = T0; CHECK(!kapi_night_window(), "中午");
    G13("/api/v1/power", &o); CHECK(seq(sget(o, "state"), "night") && nget(o, "backlight") == 3 && cJSON_IsBool(cJSON_GetObjectItem(o, "nightWindow")), "GET /power（宿主）"); cJSON_Delete(o);
    G13("/api/v1/kobi/mood", &o); CHECK(seq(sget(o, "state"), "bored") && seq(sget(o, "expression"), "blase"), "GET /kobi/mood"); cJSON_Delete(o);
}

static void t_chats(void)
{
    CASE("1.3 /chats：列表分页与游标");
    fresh("chats"); g_now = T0; CHECK(pair("r43-chats-01"), "配对"); mk_chats(); cJSON *o; char *raw; size_t rn;
    CHECK(P("1.3", "GET", "/api/v1/chats", "limit=2", NULL, NULL, &o, NULL, NULL) == 200, "list");
    cJSON *it = cJSON_GetObjectItem(o, "items");
    CHECK(cJSON_GetArraySize(it) == 2 && seq(sget(cJSON_GetArrayItem(it, 0), "id"), "3") && seq(sget(cJSON_GetArrayItem(it, 1), "id"), "2"), "按 updatedAt 降序");
    CHECK(nget(cJSON_GetArrayItem(it, 0), "count") == 8 && seq(sget(cJSON_GetObjectItem(cJSON_GetArrayItem(it, 0), "summary"), "state"), "off") && nget(cJSON_GetObjectItem(o, "usage"), "sessions") == 3, "count / summary.state（AI 未配置 = off）/ usage");
    char nx[32]; snprintf(nx, sizeof nx, "cursor=%s&limit=2", sget(o, "next")); cJSON_Delete(o);
    P("1.3", "GET", "/api/v1/chats", nx, NULL, NULL, &o, NULL, NULL);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(o, "items")) == 1 && cJSON_IsNull(cJSON_GetObjectItem(o, "next")), "第二页"); cJSON_Delete(o);
    CHECK(P("1.3", "GET", "/api/v1/chats", "cursor=999.1", NULL, NULL, &o, NULL, NULL) == 400 && seq(ecode(o), "bad_cursor"), "过期游标"); cJSON_Delete(o);
    CHECK(P("1.3", "GET", "/api/v1/chats", "limit=51", NULL, NULL, &o, NULL, NULL) == 400, "limit 上限"); cJSON_Delete(o);

    CASE("1.3 /chats/{id} 与消息分页");
    CHECK(G13("/api/v1/chats/2", &o) == 200 && nget(o, "firstQ") == 1 && nget(o, "lastQ") == 8 && seq(sget(o, "title"), "问题1-0 你好 ESP32"), "详情"); cJSON_Delete(o);
    CHECK(G13("/api/v1/chats/99", &o) == 404, "不存在"); cJSON_Delete(o);
    P("1.3", "GET", "/api/v1/chats/2/messages", "limit=3", NULL, NULL, &o, NULL, NULL); it = cJSON_GetObjectItem(o, "items");
    CHECK(cJSON_GetArraySize(it) == 3 && nget(cJSON_GetArrayItem(it, 0), "q") == 6 && nget(cJSON_GetArrayItem(it, 2), "q") == 8 && seq(sget(cJSON_GetArrayItem(it, 2), "role"), "ai") && nget(o, "next") == 6, "最新 3 条升序，next=6");
    cJSON_Delete(o);
    P("1.3", "GET", "/api/v1/chats/2/messages", "before=6&limit=10", NULL, NULL, &o, NULL, NULL); it = cJSON_GetObjectItem(o, "items");
    CHECK(cJSON_GetArraySize(it) == 5 && nget(cJSON_GetArrayItem(it, 0), "q") == 1 && cJSON_IsNull(cJSON_GetObjectItem(o, "next")), "往前翻到底"); cJSON_Delete(o);

    CASE("1.3 /chats/search");
    P("1.3", "GET", "/api/v1/chats/search", "q=esp32&limit=5", NULL, NULL, &o, NULL, NULL); it = cJSON_GetObjectItem(o, "items");
    CHECK(cJSON_GetArraySize(it) == 5 && cJSON_IsTrue(cJSON_GetObjectItem(o, "truncated")) && seq(sget(cJSON_GetArrayItem(it, 0), "chatId"), "3") && strstr(sget(cJSON_GetArrayItem(it, 0), "snippet"), "ESP32"), "不区分大小写、新会话在前、满 limit 截断");
    cJSON_Delete(o);
    P("1.3", "GET", "/api/v1/chats/search", "q=%E5%9B%9E%E7%AD%941-3", NULL, NULL, &o, NULL, NULL);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(o, "items")) == 1 && nget(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "items"), 0), "q") == 4 && cJSON_IsFalse(cJSON_GetObjectItem(o, "truncated")), "中文（URL 编码）"); cJSON_Delete(o);
    CHECK(P("1.3", "GET", "/api/v1/chats/search", "q=", NULL, NULL, &o, NULL, NULL) == 400, "空查询"); cJSON_Delete(o);

    CASE("1.3 导出（md / json / 全部）");
    CHECK(P("1.3", "GET", "/api/v1/chats/1/export", "format=md", NULL, NULL, NULL, &raw, &rn) == 200 && strstr(raw, "# 问题0-0") && strstr(raw, "**我**") && strstr(g_xh, "kobi-chat-1.md"), "md");
    free(raw);
    CHECK(P("1.3", "GET", "/api/v1/chats/1/export", "format=json", NULL, NULL, &o, NULL, NULL) == 200 && cJSON_GetArraySize(cJSON_GetObjectItem(o, "messages")) == 8, "json"); cJSON_Delete(o);
    CHECK(P("1.3", "GET", "/api/v1/chats/1/export", "format=pdf", NULL, NULL, &o, NULL, NULL) == 400, "未知格式"); cJSON_Delete(o);
    CHECK(G13("/api/v1/chats/export", &o) == 200 && cJSON_GetArraySize(cJSON_GetObjectItem(o, "chats")) == 3 && seq(sget(o, "fw"), KOBI_FW_VERSION), "全部"); cJSON_Delete(o);

    CASE("1.3 删除（单条 / 摘要 / 会话 / 清空）与事件");
    uint32_t s0 = kapi_seq(); g_chats_changed = 0;
    cl_session_t *s1 = cl_find(&g_cl, 1); if (!s1->loaded) cl_store_load_sess(s1, g_dir);
    cl_set_summary(s1, "用户问了好几次你好", 4, 1765400050); cl_store_save_sess(&g_cl, s1, g_dir);
    CHECK(G13("/api/v1/chats/1", &o) == 200 && seq(sget(cJSON_GetObjectItem(o, "summary"), "text"), "用户问了好几次你好"), "摘要可读"); cJSON_Delete(o);
    CHECK(P("1.3", "DELETE", "/api/v1/chats/1/messages/7", NULL, NULL, NULL, NULL, NULL, NULL) == 204, "删单条（未被摘要覆盖）");
    CHECK(G13("/api/v1/chats/1", &o) == 200 && nget(o, "count") == 7 && sget(cJSON_GetObjectItem(o, "summary"), "text"), "摘要保留"); cJSON_Delete(o);
    CHECK(P("1.3", "DELETE", "/api/v1/chats/1/messages/2", NULL, NULL, NULL, NULL, NULL, NULL) == 204, "删被摘要覆盖的一条");
    CHECK(G13("/api/v1/chats/1", &o) == 200 && !sget(cJSON_GetObjectItem(o, "summary"), "text"), "摘要一并清掉（不留被删内容）"); cJSON_Delete(o);
    { size_t l; char *f = rd("chats/s1.json", &l); CHECK(f && !strstr(f, "回答0-1") && strstr(f, "问题0-2") && strstr(f, "\"nq\":8"), "已落盘，序号不复用"); free(f); }
    CHECK(P("1.3", "DELETE", "/api/v1/chats/1/messages/2", NULL, NULL, NULL, &o, NULL, NULL) == 404, "再删 404"); cJSON_Delete(o);
    CHECK(P("1.3", "DELETE", "/api/v1/chats/1/summary", NULL, NULL, NULL, NULL, NULL, NULL) == 204, "清摘要");
    CHECK(P("1.3", "DELETE", "/api/v1/chats/2", NULL, NULL, NULL, NULL, NULL, NULL) == 204 && !cl_find(&g_cl, 2) && !rd("chats/s2.json", NULL), "删会话（文件也删）");
    CHECK(has_event(s0, "chats.changed", "op", "deleted") && has_event(s0, "chats.changed", "op", "updated") && g_chats_changed >= 3, "chats.changed + 页面刷新");
    CHECK(P("1.3", "DELETE", "/api/v1/chats", NULL, NULL, NULL, &o, NULL, NULL) == 400, "清空需要确认头"); cJSON_Delete(o);
    CHECK(P("1.3", "DELETE", "/api/v1/chats", NULL, NULL, "clear-all", NULL, NULL, NULL) == 204 && g_cl.n == 0 && has_event(s0, "chats.changed", "op", "cleared"), "清空");
    { char *ix = rd("chats/index.json", NULL); CHECK(ix && strstr(ix, "\"sessions\":[]"), "索引为空"); free(ix); }

    CASE("1.3 轮转：超过 1.5 MiB 从最旧删（正打开的保留）");
    mk_chats(); for (int i = 0; i < g_cl.n; i++) g_cl.s[i]->bytes = 700 * 1024;
    g_open = g_cl.s[g_cl.n - 1]->id;   /* 最旧的正打开 */
    s0 = kapi_seq();
    CHECK(kapi_chats_rotate() == 1 && g_cl.n == 2 && cl_find(&g_cl, g_open) && !cl_find(&g_cl, 2), "删掉 id=2（不含打开的 id=1）");
    CHECK(has_event(s0, "chats.changed", "op", "rotated"), "rotated 事件");
    CHECK(kapi_chats_rotate() == 0, "未超量");
    HOST.chatlog = NULL; CHECK(G13("/api/v1/chats", &o) == 404, "宿主不支持 → 404"); cJSON_Delete(o); HOST.chatlog = f_chatlog;
}

static void t_coredump(void)
{
    CASE("1.3 崩溃转储：摘要、脱敏下载、擦除、事件");
    fresh("cd"); g_now = T0; CHECK(pair("r43-cd-01"), "配对"); cJSON *o; char *raw; size_t rn;
    g_cd_on = false;
    CHECK(G13("/api/v1/coredump", &o) == 200 && cJSON_IsFalse(cJSON_GetObjectItem(o, "present")) && seq(sget(o, "state"), "none"), "无转储"); cJSON_Delete(o);
    CHECK(G13("/api/v1/coredump/file", &o) == 404, "无文件 404"); cJSON_Delete(o);
    memset(g_cd, 'A', sizeof g_cd); memcpy(g_cd, "\x7f" "ELF", 4);
    memcpy(g_cd + 100, "sk-live-0123456789abcdef", 24); memcpy(g_cd + 400, "wifi-pass-xyz", 13);
    memcpy(g_cd + 600, "Authorization: Bearer tok_SECRET_1\r\n", 36); g_cdn = 1024; g_cd_on = true; g_cd_state = "ok";
    P(NULL, "GET", "/api/v1/coredump", NULL, NULL, NULL, &o, NULL, NULL);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(o, "present")) && seq(sget(o, "reason"), "panic") && cJSON_GetArraySize(o) == 2, "旧客户端只有 present/reason（%d 项）", cJSON_GetArraySize(o)); cJSON_Delete(o);
    G13("/api/v1/coredump", &o);
    CHECK(seq(sget(o, "state"), "ok") && nget(o, "size") == 1024 && seq(sget(o, "elfSha256"), "9f3c00000000000000000000000000aa") && seq(sget(cJSON_GetObjectItem(o, "summary"), "pc"), "0x4200abcd"), "1.3 摘要"); cJSON_Delete(o);
    uint32_t s0 = kapi_seq();
    G13("/api/v1/events", NULL);
    CHECK(has_event(s0, "coredump.available", "state", "ok"), "拉事件时推 coredump.available");
    uint32_t s1 = kapi_seq(); G13("/api/v1/events", NULL); CHECK(!has_event(s1, "coredump.available", NULL, NULL), "只推一次");
    CHECK(P("1.3", "GET", "/api/v1/coredump/file", NULL, NULL, NULL, NULL, &raw, &rn) == 200 && rn == 1024, "下载");
    CHECK(!memmem(raw, rn, "sk-live-0123456789abcdef", 24) && !memmem(raw, rn, "wifi-pass-xyz", 13) && !memmem(raw, rn, "tok_SECRET_1", 12) && !memcmp(raw, "\x7f" "ELF", 4), "明文秘密已覆盖，ELF 头不动");
    CHECK(strstr(g_xh, "X-Kobi-Redacted: 3") && strstr(g_xh, "X-Kobi-Sha256: ") && strstr(g_xh, "X-Kobi-Elf-Sha256: 9f3c") && strstr(g_xh, "kobi-coredump-" KOBI_FW_VERSION "-"), "响应头 [%s]", g_xh);
    CHECK(strstr(g_xh, "X-Kobi-Format: elf") != NULL, "裸 ELF（无闪存头）标为 elf");
    { uint8_t d[32]; char hex[65]; kc_sha256(raw, rn, d); for (int i = 0; i < 32; i++) sprintf(hex + i * 2, "%02x", d[i]); CHECK(strstr(g_xh, hex) != NULL, "X-Kobi-Sha256 = 脱敏后文件"); }
    free(raw);
    CHECK(memmem(g_cd, g_cdn, "sk-live-0123456789abcdef", 24) != NULL, "宿主原始转储不被改动（脱敏在副本上）");
    g_cd_state = "overflow"; CHECK(G13("/api/v1/coredump/file", &o) == 409 && seq(ecode(o), "corrupt"), "溢出 409"); cJSON_Delete(o); g_cd_state = "ok";
    CHECK(P("1.3", "DELETE", "/api/v1/coredump", NULL, NULL, NULL, NULL, NULL, NULL) == 204 && g_cd_erased == 1 && !g_cd_on, "擦除");
    g_cd_on = true; s1 = kapi_seq(); G13("/api/v1/events", NULL); CHECK(has_event(s1, "coredump.available", NULL, NULL), "擦除后再有新转储：再推一次");
    /* 真实设备布局：24 字节头 + ELF + CRC32 —— 下载件的 CRC 必须仍然有效（esp-coredump 会核对） */
    { size_t N = 1024; memset(g_cd, 'A', N); uint32_t w[6] = {(uint32_t)N, 0x201, 3, 0x158, 0, 0x17};
      for (int i = 0; i < 6; i++) for (int k = 0; k < 4; k++) g_cd[i * 4 + k] = (uint8_t)(w[i] >> (8 * k));
      memcpy(g_cd + 24, "\x7f" "ELF", 4); memcpy(g_cd + 300, "sk-live-0123456789abcdef", 24);
      uint32_t c0 = crc32_buf(0, g_cd, N - 4); for (int k = 0; k < 4; k++) g_cd[N - 4 + k] = (uint8_t)(c0 >> (8 * k)); g_cdn = N;
      CHECK(P("1.3", "GET", "/api/v1/coredump/file", NULL, NULL, NULL, NULL, &raw, &rn) == 200 && rn == N, "下载（闪存布局）");
      uint32_t c1 = crc32_buf(0, raw, rn - 4), st = (uint32_t)(uint8_t)raw[rn - 4] | (uint32_t)(uint8_t)raw[rn - 3] << 8 | (uint32_t)(uint8_t)raw[rn - 2] << 16 | (uint32_t)(uint8_t)raw[rn - 1] << 24;
      CHECK(!memmem(raw, rn, "sk-live-0123456789abcdef", 24) && c1 == st && !memcmp(raw, g_cd, 28), "已脱敏、CRC 重算有效、头不动");
      CHECK(strstr(g_xh, "X-Kobi-Format: idf-raw-crc32") != NULL, "响应头 X-Kobi-Format [%s]", g_xh);
      free(raw); }
}

/* App「刚连上」：开机后第一次带令牌请求、或距上次 ≥ 600 秒才算；期间连续请求不重复触发；未配对请求不算 */
static int g_appc;
static void f_appc(void) { g_appc++; }
static void t_app_connected(void)
{
    CASE("App 刚连上 → 宿主回调（情绪好奇）");
    fresh("appc"); g_now = T0; g_appc = 0;
    J("GET", "/api/v1/hello", NULL, NULL); CHECK(g_appc == 0, "未鉴权请求不算");
    CHECK(pair("cli-appc"), "配对");
    J("GET", "/api/v1/status", NULL, NULL); CHECK(g_appc == 1, "配对后第一次带令牌请求触发（%d）", g_appc);
    g_now += 5; J("GET", "/api/v1/settings", NULL, NULL); g_now += 30; J("GET", "/api/v1/events", NULL, NULL);
    CHECK(g_appc == 1, "轮询中不重复触发（%d）", g_appc);
    g_now += 599; J("GET", "/api/v1/events", NULL, NULL); CHECK(g_appc == 1, "间隔 599 秒不算重连（%d）", g_appc);
    g_now += 600; J("GET", "/api/v1/events", NULL, NULL); CHECK(g_appc == 2, "间隔 ≥ 600 秒再次触发（%d）", g_appc);
    char keep[96]; snprintf(keep, sizeof keep, "%s", g_auth);
    kapi_init(&HOST); snprintf(g_auth, sizeof g_auth, "%s", keep); g_now += 3;   /* 模拟重启：令牌落盘保留，运行时记录清零 */
    J("GET", "/api/v1/status", NULL, NULL); CHECK(g_appc == 3, "重启后第一次请求触发（%d）", g_appc);
    g_auth[0] = 0; J("GET", "/api/v1/status", NULL, NULL); CHECK(g_appc == 3, "无令牌 401 不算");
}

/* r4.3.1 配网收尾：POST /api/v1/wifi/prov/done → 宿主关热点；返回调用时热点是否开着；须鉴权、只认 POST；宿主没实现时 apOpen=false */
static int g_pd_calls; static bool g_pd_open;
static bool f_prov_done(void) { g_pd_calls++; bool o = g_pd_open; g_pd_open = false; return o; }
static void t_prov_done(void)
{
    CASE("r4.3.1 配网收尾 /wifi/prov/done");
    fresh("provdone"); g_now = T0 + 7200; g_pd_calls = 0; g_pd_open = true; cJSON *o = NULL;
    g_auth[0] = 0; CHECK(J("POST", "/api/v1/wifi/prov/done", NULL, &o) == 401 && g_pd_calls == 0, "未鉴权 401 且不关热点"); cJSON_Delete(o); o = NULL;
    CHECK(pair("r431-prov-01"), "配对");
    CHECK(J("GET", "/api/v1/wifi/prov/done", NULL, &o) == 405 && seq(ecode(o), "method_not_allowed") && g_pd_calls == 0, "GET → 405"); cJSON_Delete(o); o = NULL;
    CHECK(J("POST", "/api/v1/wifi/prov/done", "{}", &o) == 200 && cJSON_IsTrue(cJSON_GetObjectItem(o, "ok")) && cJSON_IsTrue(cJSON_GetObjectItem(o, "apOpen")) && g_pd_calls == 1, "热点开着 → 200 apOpen:true，宿主被调用一次"); cJSON_Delete(o); o = NULL;
    CHECK(J("POST", "/api/v1/wifi/prov/done", NULL, &o) == 200 && cJSON_IsFalse(cJSON_GetObjectItem(o, "apOpen")) && g_pd_calls == 2, "再调（已关）→ apOpen:false，幂等"); cJSON_Delete(o); o = NULL;
    HOST.wifi_prov_done = NULL; kapi_init(&HOST);
    CHECK(J("POST", "/api/v1/wifi/prov/done", NULL, &o) == 200 && cJSON_IsFalse(cJSON_GetObjectItem(o, "apOpen")), "宿主未实现 → 200 apOpen:false"); cJSON_Delete(o);
    HOST.wifi_prov_done = f_prov_done; kapi_init(&HOST);
}

int main(void)
{
    tz("CST-8"); srand(43);
    if (system("mkdir -p build-host/r43")) {}
    cl_init(&g_cl);
    HOST.chatlog = f_chatlog; HOST.chat_open_id = f_open; HOST.coredump = f_coredump; HOST.coredump_raw = f_cdraw; HOST.coredump_erase = f_cderase;
    HOST.secrets = f_secrets; HOST.power_get = f_power; HOST.mood_get = f_mood; HOST.changed = f_changed; HOST.app_connected = f_appc; HOST.wifi_prov_done = f_prov_done;
    g_now = utc(2026, 12, 9, 4, 0);
    t_version_settings(); t_chats(); t_coredump(); t_app_connected(); t_prov_done();
    printf("r4.3 协议验收：通过 %d 项，失败 %d 项\n", passes, fails);
    return fails ? 1 : 0;
}
