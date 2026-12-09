/* r4.1 验收：评审《Kobi 需要修复与改进》固件侧全部可在主机上复现的场景（每个用例名带评审章节号）。
 * 在进程内驱动真实的 kapi.c / r3_store.c / r3_life.c / r41_logic.c / kapi_crypto.c：可控时钟、可注入的单文件写失败（kfs_fail_match）、
 * 只读数据区（kfs_readonly）、随机源开关。真机才能验证的（界面心跳、mDNS、WebSocket 发送超时、Flash cache）见 NOTES「未真机验证」。
 * 构建：tests/run_tests.sh（与 test_api 同一组源文件 + -DKAPI_TEST）。 */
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
static void f_info(cJSON *o) { cJSON_AddStringToObject(o, "sn", "KB-R41T01"); }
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
    snprintf(g_dir, sizeof g_dir, "build-host/r41/%s", tag); char cmd[400]; snprintf(cmd, sizeof cmd, "rm -rf %s && mkdir -p %s/chats", g_dir, g_dir); if (system(cmd)) {}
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

/* ====================================================================== §1 数据链路 */
static void t_restore(void)
{
    CASE("1.1 恢复：第二项写入失败 → 已替换的全部回滚，两端指出失败项，重启后仍一致");
    fresh("restore"); g_now = T0; CHECK(pair("restore-cli-01"), "配对");
    cJSON *o; J("POST", "/api/v1/notes", "{\"text\":\"原便签\"}", NULL);
    size_t nl = 0; char *notes0 = rd("notes.json", &nl); char *stars0 = rd("stars.json", NULL);
    const char *nb = "[{\"id\":7,\"title\":\"备份里的便签\",\"blocks\":[],\"pinned\":false,\"ts\":1}]";
    const char *sb = "[{\"id\":\"s1\",\"what\":\"备份星\",\"summary\":\"x\",\"importance\":1,\"status\":\"kept\",\"createdAt\":1,\"happenedAt\":1}]";
    char mf[512]; snprintf(mf, sizeof mf, "{\"manifest\":{\"files\":[{\"name\":\"notes.json\",\"size\":%zu,\"crc32\":%u},{\"name\":\"stars.json\",\"size\":%zu,\"crc32\":%u}]}}",
                          strlen(nb), (unsigned)kc_crc32(0, nb, strlen(nb)), strlen(sb), (unsigned)kc_crc32(0, sb, strlen(sb)));
    CHECK(J11("POST", "/api/v1/restore/begin", mf, &o) == 200 && cJSON_GetArraySize(cJSON_GetObjectItem(o, "plan")) == 2, "begin 带 plan"); cJSON_Delete(o);
    CHECK(call("PUT", "/api/v1/restore/files/notes.json", "offset=0", nb, strlen(nb), true, NULL, NULL) == 200, "上传 notes");
    CHECK(call("PUT", "/api/v1/restore/files/stars.json", "offset=0", sb, strlen(sb), true, NULL, NULL) == 200, "上传 stars");
    uint32_t seq = kapi_seq();
    kfs_fail_match = "stars.json";
    int st = J11("POST", "/api/v1/restore/commit", NULL, &o);
    CHECK(st == 500 && !strcmp(ecode(o), "io_error"), "commit 第二项失败 → 500 io_error（实际 %d）", st); cJSON_Delete(o);
    kfs_fail_match = NULL;
    CHECK(has_event(seq, "restore", "state", "failed") && !has_event(seq, "restore", "state", "done"), "restore 事件 failed，不再报 done");
    J("GET", "/api/v1/restore", NULL, &o); cJSON *t = cJSON_GetObjectItem(o, "task");
    CHECK(!strcmp(sget(t, "state"), "failed") && cJSON_GetArraySize(cJSON_GetObjectItem(t, "failed")) >= 1, "任务 failed + failed[] 列出失败项"); cJSON_Delete(o);
    char *notes1 = rd("notes.json", NULL);
    CHECK(notes0 && notes1 && !strcmp(notes0, notes1), "notes.json 回滚到恢复前");
    kapi_init(&HOST);   /* 重启 */
    char *notes2 = rd("notes.json", NULL); char *stars2 = rd("stars.json", NULL);
    CHECK(notes2 && !strcmp(notes0, notes2) && ((!stars0 && !stars2) || (stars0 && stars2 && !strcmp(stars0, stars2))), "重启后仍是恢复前的一致版本");
    free(notes0); free(notes1); free(notes2); free(stars0); free(stars2);

    CASE("1.1 只恢复便签：备份后新增的星星仍在");
    kapi_star_add("备份后新增", "新星", NULL, 1, "对话", NULL, "kept");
    snprintf(mf, sizeof mf, "{\"manifest\":{\"files\":[{\"name\":\"notes.json\",\"size\":%zu,\"crc32\":%u},{\"name\":\"stars.json\",\"size\":%zu,\"crc32\":%u}]},\"apply\":[\"notes.json\"]}",
             strlen(nb), (unsigned)kc_crc32(0, nb, strlen(nb)), strlen(sb), (unsigned)kc_crc32(0, sb, strlen(sb)));
    CHECK(J11("POST", "/api/v1/restore/begin", mf, &o) == 200 && cJSON_GetArraySize(cJSON_GetObjectItem(o, "plan")) == 1, "apply 只计划 notes"); cJSON_Delete(o);
    CHECK(call("PUT", "/api/v1/restore/files/notes.json", "offset=0", nb, strlen(nb), true, NULL, NULL) == 200, "上传 notes");
    CHECK(call("PUT", "/api/v1/restore/files/stars.json", "offset=0", sb, strlen(sb), true, NULL, NULL) == 404, "apply 外的文件不收");
    CHECK(J11("POST", "/api/v1/restore/commit", NULL, &o) == 202 && !strcmp(sget(cJSON_GetObjectItem(o, "task"), "state"), "succeeded"), "commit 成功，任务 succeeded"); cJSON_Delete(o);
    J("GET", "/api/v1/stars", NULL, &o); bool still = false; cJSON *it; cJSON_ArrayForEach(it, cJSON_GetObjectItem(o, "items")) if (!strcmp(sget(it, "what"), "备份后新增")) still = true;
    CHECK(still, "新增星星仍在"); cJSON_Delete(o);
    J("GET", "/api/v1/notes", NULL, &o); CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(o, "items")) == 1 && nget(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "items"), 0), "id") == 7, "便签换成备份"); cJSON_Delete(o);

    CASE("评审 2·配套数据恢复：手机开始后离开 5 分钟，设备主动回收，可重新开始");
    CHECK(J11("POST", "/api/v1/restore/begin", mf, &o) == 200, "begin"); cJSON_Delete(o);
    CHECK(J11("POST", "/api/v1/restore/begin", mf, NULL) == 409, "会话中再次 begin → busy");
    g_now += 301; kapi_tick();
    J("GET", "/api/v1/restore", NULL, &o); CHECK(cJSON_IsNull(cJSON_GetObjectItem(o, "session")) && !strcmp(sget(cJSON_GetObjectItem(o, "task"), "state"), "expired"), "定时维护回收过期会话，任务 expired"); cJSON_Delete(o);
    CHECK(J11("POST", "/api/v1/restore/begin", mf, NULL) == 200, "回收后可重新开始"); J("POST", "/api/v1/restore/abort", NULL, NULL);
}

static void t_corrupt(void)
{
    CASE("1.2 损坏主档 + 健康备份：从备份读出，第一次写入把主档修好");
    fresh("corrupt"); g_now = T0; CHECK(pair("corrupt-cli-01"), "配对");
    J("POST", "/api/v1/notes", "{\"text\":\"甲\"}", NULL); J("POST", "/api/v1/notes", "{\"text\":\"乙\"}", NULL);
    char *good = rd("notes.json", NULL); wr("notes.json.bak", good); wr("notes.json", "{oops");
    kapi_init(&HOST);
    cJSON *o; int st = J("GET", "/api/v1/notes", NULL, &o);
    CHECK(st == 200 && !strcmp(sget(o, "source"), "backup") && cJSON_GetArraySize(cJSON_GetObjectItem(o, "items")) == 2, "source=backup，两条都在（%d）", st); cJSON_Delete(o);
    CHECK(J("POST", "/api/v1/notes", "{\"text\":\"丙\"}", NULL) == 201, "可写");
    J("GET", "/api/v1/notes", NULL, &o); CHECK(!strcmp(sget(o, "source"), "file") && cJSON_GetArraySize(cJSON_GetObjectItem(o, "items")) == 3, "主档已修好，3 条"); cJSON_Delete(o);
    free(good);

    CASE("1.2 主档与备份都损坏：500 data_corrupt，任何写入都被拒，原文件不动");
    wr("notes.json", "[{\"id\":1,\"broken"); wr("notes.json.bak", "also broken");
    kapi_init(&HOST);
    st = J("GET", "/api/v1/notes", NULL, &o); CHECK(st == 500 && !strcmp(ecode(o), "data_corrupt"), "GET → data_corrupt（%d）", st); cJSON_Delete(o);
    st = J("POST", "/api/v1/notes", "{\"text\":\"新条目\"}", &o); CHECK(st == 500 && !strcmp(ecode(o), "data_corrupt"), "POST 被拒（%d）", st); cJSON_Delete(o);
    char *a = rd("notes.json", NULL), *b = rd("notes.json.bak", NULL);
    CHECK(a && b && !strcmp(a, "[{\"id\":1,\"broken") && !strcmp(b, "also broken"), "两份原文件逐字未动"); free(a); free(b);

    CASE("1.2 真正首次创建：source=new，从空集合开始");
    wr("notes.json", NULL); wr("notes.json.bak", NULL); kapi_init(&HOST);
    J("GET", "/api/v1/notes", NULL, &o); CHECK(!strcmp(sget(o, "source"), "new") && cJSON_GetArraySize(cJSON_GetObjectItem(o, "items")) == 0, "new"); cJSON_Delete(o);
    CHECK(J("POST", "/api/v1/notes", "{\"text\":\"第一条\"}", NULL) == 201, "可新建");

    CASE("写盘失败不再报成功：只读 507、其他 500 io_error");
    kfs_fail_match = "notes.json"; st = J("POST", "/api/v1/notes", "{\"text\":\"写不进去\"}", &o); CHECK(st == 500 && !strcmp(ecode(o), "io_error"), "io_error（%d）", st); cJSON_Delete(o); kfs_fail_match = NULL;
    kfs_readonly = true; st = J("POST", "/api/v1/notes", "{\"text\":\"只读\"}", &o); CHECK(st == 507 && !strcmp(ecode(o), "storage_readonly"), "storage_readonly（%d）", st); cJSON_Delete(o); kfs_readonly = false;
}

static void t_notes(void)
{
    CASE("1.3 一行 80 个汉字：标题 40 + 正文 40（cont），逐字读回");
    fresh("notes"); g_now = T0; CHECK(pair("notes-cli-001"), "配对");
    char t80[400] = ""; for (int i = 0; i < 80; i++) strcat(t80, i < 40 ? "春" : "秋");
    char b[2400]; snprintf(b, sizeof b, "{\"text\":\"%s\"}", t80);
    cJSON *o; CHECK(J("POST", "/api/v1/notes", b, &o) == 201, "新建");
    cJSON *bl = cJSON_GetObjectItem(o, "blocks");
    CHECK(cJSON_GetArraySize(bl) == 1 && cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetArrayItem(bl, 0), "cont")) && !strcmp(sget(o, "text"), t80), "正文 1 块 cont，text 与提交逐字相同");
    cJSON_Delete(o);

    CASE("1.3 多行长文：每个字、换行、块数上限");
    char big[7000] = "标题行\n"; for (int i = 0; i < 12; i++) { char ln[400]; snprintf(ln, sizeof ln, "第%02d行", i); for (int k = 0; k < 40; k++) strcat(ln, "字"); strcat(big, ln); if (i < 11) strcat(big, "\n"); }
    strcat(big, "\n\n空行之后\n- [ ] 不是勾选框");
    cJSON *bo = cJSON_CreateObject(); cJSON_AddStringToObject(bo, "text", big); char *bs = cJSON_PrintUnformatted(bo); cJSON_Delete(bo);
    CHECK(J("POST", "/api/v1/notes", bs, &o) == 201 && !strcmp(sget(o, "text"), big), "多行逐字读回（含空行）"); free(bs);
    { cJSON *x; bool lim = true; cJSON_ArrayForEach(x, cJSON_GetObjectItem(o, "blocks")) if (strlen(sget(x, "v")) > 500 * 4) lim = false; CHECK(lim, "每块 ≤ 500 字"); }
    cJSON_Delete(o);
    char *over = malloc(2002 * 3 + 32); strcpy(over, "{\"text\":\""); for (int i = 0; i < 2001; i++) strcat(over, "多"); strcat(over, "\"}");
    CHECK(J("POST", "/api/v1/notes", over, &o) == 400 && !strcmp(ecode(o), "too_long"), "2001 字整条拒绝 too_long"); cJSON_Delete(o); free(over);

    CASE("1.3 旧 App 置顶带原 text：勾选框和勾选值保留");
    CHECK(J("POST", "/api/v1/notes", "{\"title\":\"出门\",\"blocks\":[{\"t\":\"check\",\"v\":\"带伞\",\"c\":true},{\"t\":\"text\",\"v\":\"钥匙\"}]}", &o) == 201, "勾选便签");
    char path[64]; snprintf(path, sizeof path, "/api/v1/notes/%d", (int)nget(o, "id")); char pb[200]; snprintf(pb, sizeof pb, "{\"text\":\"%s\",\"pinned\":true,\"ver\":%d}", "出门\\n带伞\\n钥匙", (int)nget(o, "ver")); cJSON_Delete(o);
    CHECK(J("PATCH", path, pb, &o) == 200, "旧 App PATCH");
    cJSON *b0 = cJSON_GetArrayItem(cJSON_GetObjectItem(o, "blocks"), 0);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(o, "pinned")) && !strcmp(sget(b0, "t"), "check") && cJSON_IsTrue(cJSON_GetObjectItem(b0, "c")) && !strcmp(sget(b0, "v"), "带伞"), "块类型 check、勾选值 true 保留"); cJSON_Delete(o);
    CHECK(J("PATCH", path, "{\"pinned\":false}", &o) == 200 && !strcmp(sget(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "blocks"), 0), "t"), "check"), "1.1 App 只发 pinned"); cJSON_Delete(o);
}

static void t_dream_star(void)
{
    CASE("1.4 白日梦存星：先写星失败 → 500，重试恰好一颗，双向一致");
    fresh("dreamstar"); g_now = T0; CHECK(pair("dreams-cli-001"), "配对");
    CHECK(kapi_dream_add("会飞的饭盒", "正文", "午饭", "happy", "c1"), "生成梦");
    cJSON *o; J("GET", "/api/v1/dreams", NULL, &o); char did[24]; snprintf(did, sizeof did, "%s", sget(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "items"), 0), "id")); cJSON_Delete(o);
    char p[80]; snprintf(p, sizeof p, "/api/v1/dreams/%s/star", did);
    kfs_fail_match = "stars.json"; int st = J("POST", p, NULL, &o); kfs_fail_match = NULL;
    CHECK(st == 500 && !strcmp(ecode(o), "io_error"), "星写失败 → io_error（%d）", st); cJSON_Delete(o);
    CHECK(count_from_dream(did) == 0, "没有半颗星");
    CHECK(J("POST", p, NULL, &o) == 201, "重试成功"); char sid[24]; snprintf(sid, sizeof sid, "%s", sget(o, "id")); cJSON_Delete(o);
    CHECK(J("POST", p, NULL, &o) == 409 && !strcmp(ecode(o), "conflict"), "再存 → conflict（不重复）"); cJSON_Delete(o);
    CHECK(count_from_dream(did) == 1, "恰好一颗");
    J("GET", "/api/v1/dreams", NULL, &o); CHECK(!strcmp(sget(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "items"), 0), "starId"), sid), "梦 → 星 starId 一致"); cJSON_Delete(o);

    CASE("1.4 白日梦存星：后写梦失败 → 回滚刚建的星，重试恰好一颗");
    CHECK(kapi_dream_add("月亮便利店", "正文2", "夜宵", "calm", "c2"), "第二个梦");
    J("GET", "/api/v1/dreams", NULL, &o); char d2[24] = ""; cJSON *it; cJSON_ArrayForEach(it, cJSON_GetObjectItem(o, "items")) if (!strcmp(sget(it, "title"), "月亮便利店")) snprintf(d2, sizeof d2, "%s", sget(it, "id")); cJSON_Delete(o);
    snprintf(p, sizeof p, "/api/v1/dreams/%s/star", d2);
    kfs_fail_match = "dreams.json"; st = J("POST", p, NULL, &o); kfs_fail_match = NULL;
    CHECK(st == 500, "梦写失败 → 500（%d）", st); cJSON_Delete(o);
    CHECK(count_from_dream(d2) == 0, "刚建的星已回滚");
    CHECK(J("POST", p, NULL, NULL) == 201 && count_from_dream(d2) == 1, "重试后恰好一颗");
    kapi_init(&HOST); CHECK(count_from_dream(d2) == 1 && count_from_dream(did) == 1, "重启后仍各一颗");
}

/* ---- 1.5 跨线程调用生命周期（main/hal_esp_net.c 的 kjob 用同一套 kcall） ---- */
static int g_freed;
static void pl_free(void *p) { g_freed++; free(p); }
static void t_kcall(void)
{
    CASE("1.5 正常完成：两侧各放一次，只释放一次");
    g_freed = 0; kcall_t *c = kcall_new(malloc(8), pl_free);
    CHECK(kcall_begin(c), "UI 开始"); kcall_finish(c); CHECK(kcall_done(c), "完成可读"); kcall_release(c); CHECK(g_freed == 0, "一侧放手不释放"); kcall_release(c); CHECK(g_freed == 1, "两侧放手释放一次");
    CASE("1.5 排队中被取消：UI 不再执行（不会在 504 之后改数据）");
    g_freed = 0; c = kcall_new(malloc(8), pl_free); kcall_cancel(c); kcall_release(c);   /* HTTP 侧超时放弃 */
    CHECK(!kcall_begin(c), "UI 看到已取消就跳过"); kcall_release(c); CHECK(g_freed == 1, "释放一次");
    CASE("1.5 超时后 UI 晚完成：负载保活、只释放一次");
    g_freed = 0; c = kcall_new(malloc(8), pl_free); CHECK(kcall_begin(c), "UI 已开始"); kcall_cancel(c); CHECK(!kcall_done(c), "HTTP 侧放弃时未完成"); kcall_release(c);
    CHECK(g_freed == 0, "UI 还在用，未释放"); kcall_finish(c); kcall_release(c); CHECK(g_freed == 1, "UI 放手后释放一次");
}

/* ====================================================================== §2 交互与运行 */
static cJSON *mk_alarm_obj(const char *hhmm, const char *rep, const char *days)
{
    char b[160]; snprintf(b, sizeof b, "{\"time\":\"%s\",\"repeat\":\"%s\",\"days\":%s,\"enabled\":true}", hhmm, rep, days); return cJSON_Parse(b);
}
static void t_alarm(void)
{
    CASE("2·闹钟：纽约 2026-03-07 中午查次日 07:30（春季换时）→ 当地 07:30 EDT");
    tz("EST5EDT,M3.2.0,M11.1.0");
    cJSON *a = mk_alarm_obj("07:30", "daily", "[0,1,2,3,4,5,6]");
    int64_t n = kapi_alarm_next_after(a, utc(2026, 3, 7, 17, 0));
    CHECK(n == utc(2026, 3, 8, 11, 30), "得 %lld，期望 %lld（07:30 EDT）", (long long)n, (long long)utc(2026, 3, 8, 11, 30));
    CASE("2·闹钟：秋季换时 2026-11-01 07:30 EST");
    n = kapi_alarm_next_after(a, utc(2026, 10, 31, 16, 0)); CHECK(n == utc(2026, 11, 1, 12, 30), "得 %lld", (long long)n); cJSON_Delete(a);
    CASE("2·闹钟：春季跳过的 02:30 → 03:30 EDT；秋季重复的 01:30 只响一次");
    a = mk_alarm_obj("02:30", "daily", "[0,1,2,3,4,5,6]"); n = kapi_alarm_next_after(a, utc(2026, 3, 8, 5, 0)); CHECK(n == utc(2026, 3, 8, 7, 30), "跳过时刻顺延到 03:30 EDT（得 %lld）", (long long)n); cJSON_Delete(a);
    a = mk_alarm_obj("01:30", "daily", "[0,1,2,3,4,5,6]"); n = kapi_alarm_next_after(a, utc(2026, 11, 1, 4, 0));
    CHECK(n == utc(2026, 11, 1, 5, 30) || n == utc(2026, 11, 1, 6, 30), "重复的 01:30 取其一（EDT 或 EST，由 C 库 mktime 决定），得 %lld", (long long)n);
    cJSON *lr = cJSON_AddObjectToObject(a, "lastRing"); cJSON_AddNumberToObject(lr, "at", (double)n); cJSON_AddStringToObject(lr, "result", "ringing");
    int64_t n2 = kapi_alarm_next_after(a, n); CHECK(n2 == utc(2026, 11, 2, 6, 30), "同一本地日期不再响（下一次是 11-02 01:30 EST，得 %lld）", (long long)n2); cJSON_Delete(a);
    CASE("2·闹钟：中国时区对照");
    tz("CST-8"); a = mk_alarm_obj("07:30", "daily", "[0,1,2,3,4,5,6]"); n = kapi_alarm_next_after(a, utc(2026, 3, 7, 4, 0)); CHECK(n == utc(2026, 3, 7, 23, 30), "得 %lld", (long long)n); cJSON_Delete(a);

    CASE("2·勿扰与闹钟：四种组合，到点结果与一次性闹钟消耗一致");
    static const struct { bool dnd, allow; const char *ev; } C4[] = {{false, false, "alarm.ring"}, {false, true, "alarm.ring"}, {true, true, "alarm.ring"}, {true, false, "alarm.muted"}};
    for (int k = 0; k < 4; k++) {
        fresh("alarmdnd"); tz("CST-8"); g_now = T0 + 30; CHECK(pair("alarm-cli-0001"), "配对");
        char hm[8]; { time_t x = (time_t)(g_now + 60); struct tm lt; localtime_r(&x, &lt); snprintf(hm, sizeof hm, "%02d:%02d", lt.tm_hour, lt.tm_min); }
        char sb[120]; snprintf(sb, sizeof sb, "{\"dnd\":%s,\"dndScheduled\":false,\"dndAllowAlarm\":%s}", C4[k].dnd ? "true" : "false", C4[k].allow ? "true" : "false");
        CHECK(J("PATCH", "/api/v1/settings/notify", sb, NULL) == 200, "设置勿扰");
        char ab[80]; snprintf(ab, sizeof ab, "{\"time\":\"%s\",\"label\":\"起床\"}", hm);
        cJSON *o; CHECK(J("POST", "/api/v1/alarms", ab, &o) == 201, "一次性闹钟（下一分钟 %s）", hm); char id[24]; snprintf(id, sizeof id, "%s", sget(o, "id")); cJSON_Delete(o);
        kapi_tick(); uint32_t seq = kapi_seq(); int rings = g_ring_calls;
        g_now += 60; kapi_tick();
        bool muted = !strcmp(C4[k].ev, "alarm.muted");
        CHECK(has_event(seq, C4[k].ev, "id", id) && !has_event(seq, muted ? "alarm.ring" : "alarm.muted", NULL, NULL), "dnd=%d allow=%d → %s", C4[k].dnd, C4[k].allow, C4[k].ev);
        CHECK((g_ring_calls - rings == 1) == !muted, "设备响铃界面：%s", muted ? "不弹" : "弹出");
        char p[64]; snprintf(p, sizeof p, "/api/v1/alarms/%s", id); J("GET", p, NULL, &o);
        CHECK(cJSON_IsFalse(cJSON_GetObjectItem(o, "enabled")) && !strcmp(sget(cJSON_GetObjectItem(o, "lastRing"), "result"), muted ? "muted" : "ringing"), "一次性闹钟已消耗、lastRing 记录结果"); cJSON_Delete(o);
    }
}
static void t_calendar(void)
{
    CASE("2·日程：23:40 当天新建 → 次日 00:00；提醒默认 = sched.remindLead");
    struct tm now = {0}; now.tm_year = 126; now.tm_mon = 11; now.tm_mday = 9; now.tm_hour = 23; now.tm_min = 40;
    sch_ev_t e; sch_new_default(&now, 2026, 12, 9, 5, &e);
    CHECK(e.y == 2026 && e.m == 12 && e.d == 10 && e.hh == 0 && e.mm == 0 && e.remind == 5, "得 %d-%d-%d %02d:%02d 提前 %d", e.y, e.m, e.d, e.hh, e.mm, e.remind);
    sch_new_default(&now, 2026, 12, 20, 15, &e); CHECK(e.d == 20 && e.hh == 0 && e.remind == 15, "明确选了别的日期：保留该日期");
    now.tm_hour = 10; now.tm_min = 5; sch_new_default(&now, 0, 0, 0, 7, &e); CHECK(e.d == 9 && e.hh == 11 && e.remind == 10, "非法提前量按 10");

    CASE("4·日程：错过提醒——补报窗口内补报，更晚只记「错过」，新建前的发生不追溯");
    sch_ev_t c = {0}; c.id = 1; c.y = 2026; c.m = 12; c.d = 9; c.hh = 9; c.mm = 0; c.remind = 10; c.repeat = 0;
    int64_t o = sch_min(2026, 12, 9, 9, 0); int k;
    c.fired = sch_min(2026, 12, 8, 20, 0);   /* 昨晚新建 */
    CHECK(sch_check(&c, sch_min(2026, 12, 9, 8, 52), &k) == o && k == SCH_FK_ON_TIME, "正常窗口：准时");
    CHECK(sch_check(&c, sch_min(2026, 12, 9, 9, 40), &k) == o && k == SCH_FK_LATE, "关机到 09:40 开机：60 分钟内补报");
    CHECK(sch_check(&c, sch_min(2026, 12, 9, 13, 0), &k) == o && k == SCH_FK_MISSED, "13:00 才开机：记错过");
    CHECK(sch_check(&c, sch_min(2026, 12, 10, 12, 0), &k) < 0, "超过 24 小时不追溯");
    c.fired = o; CHECK(sch_check(&c, sch_min(2026, 12, 9, 9, 40), &k) < 0, "已处理的不重复");
    c.fired = sch_min(2026, 12, 9, 10, 0); CHECK(sch_check(&c, sch_min(2026, 12, 9, 10, 1), &k) < 0, "新建（10:00）之前的 09:00 不算错过");
    sch_ev_t r = c; r.repeat = 1; r.fired = sch_min(2026, 12, 7, 9, 0);   /* 每天；关机两天 */
    CHECK(sch_check(&r, sch_min(2026, 12, 9, 12, 0), &k) == o && k == SCH_FK_MISSED, "每天重复：只记最近一次错过（今天 09:00）");
    sch_ev_t no = c; no.remind = -1; no.fired = 0; CHECK(sch_check(&no, sch_min(2026, 12, 9, 9, 40), &k) < 0, "不提醒的日程不记");
    char *js = sch_to_json(&c, 1, NULL); c.fk = SCH_FK_LATE; char *js2 = sch_to_json(&c, 1, NULL); sch_ev_t back[1]; int nb = 0;
    CHECK(sch_parse(js2, back, 1, NULL, &nb) == 1 && back[0].fk == SCH_FK_LATE && strstr(js2, "\"fk\":2") && !strstr(js, "\"fk\""), "fk 写盘读回"); free(js); free(js2);
}
static void t_draw_order(void)
{
    CASE("2·画板：25 幅，最新排最前，第一幅与最新一幅都在排序里");
    cJSON *a = cJSON_CreateArray();
    for (int i = 1; i <= 25; i++) { cJSON *x = cJSON_CreateObject(); cJSON_AddNumberToObject(x, "id", i); cJSON_AddNumberToObject(x, "ts", 1000 + i); char n[16]; snprintf(n, sizeof n, "画%02d", i); cJSON_AddStringToObject(x, "name", n); cJSON_AddItemToArray(a, x); }
    int idx[32]; int n = arts_order(a, idx, 32);
    CHECK(n == 25 && idx[0] == 24 && idx[24] == 0, "n=%d 首=%d 末=%d", n, idx[0], idx[24]);
    bool desc = true; for (int i = 1; i < n; i++) if (nget(cJSON_GetArrayItem(a, idx[i - 1]), "ts") < nget(cJSON_GetArrayItem(a, idx[i]), "ts")) desc = false; CHECK(desc, "严格按时间降序");
    cJSON_Delete(a);
}
static void t_extract(void)
{
    CASE("2·自动提炼：第一次中途断网不推进；同一会话又聊六轮后半段能提炼、前半段不重复");
    mx_mark_t m = {0}; int from;
    CHECK(mx_should_auto(7, 12, &m, 6, &from) && from == 0, "12 条新消息 → 从 0 开始");
    mx_on_result(&m, 7, 12, MX_ERR_NET); CHECK(m.upto == 0, "断网不推进");
    CHECK(mx_should_auto(7, 12, &m, 6, &from) && from == 0, "可重试");
    mx_on_result(&m, 7, 12, MX_OK_ITEMS); CHECK(m.sess == 7 && m.upto == 12, "成功推进到 12");
    CHECK(!mx_should_auto(7, 14, &m, 6, &from), "只多 2 条不触发");
    CHECK(mx_should_auto(7, 24, &m, 6, &from) && from == 12, "又聊六轮（+12 条）→ 只提炼 12 之后");
    mx_on_result(&m, 7, 24, MX_ERR_PARSE); CHECK(m.upto == 12, "解析错误不推进");
    mx_on_result(&m, 7, 24, MX_OK_EMPTY); CHECK(m.upto == 24, "空数组 = 本段没有值得保留的，标为已处理");
    CHECK(mx_window_start(12, 100, 40) == 60, "窗口只送最后 40 条");
}
static void t_dreams_full(void)
{
    CASE("2·白日梦：60 个全是收藏 → 自动生成暂停，60 个齐全；手动生成先告诉移除哪一项");
    fresh("dreamsfull"); g_now = T0; CHECK(pair("dreamsfull-cli"), "配对");
    for (int i = 0; i < 60; i++) { char t[16]; snprintf(t, sizeof t, "梦%02d", i); g_now++; kapi_dream_add(t, "正文", "x", "calm", "c"); }
    cJSON *o; J("GET", "/api/v1/dreams", NULL, &o); cJSON *it; int n = 0;
    cJSON_ArrayForEach(it, cJSON_GetObjectItem(o, "items")) { char p[64]; snprintf(p, sizeof p, "/api/v1/dreams/%s", sget(it, "id")); J("PATCH", p, "{\"favorite\":true}", NULL); n++; }
    cJSON_Delete(o); CHECK(n == 60, "60 个");
    char old[16] = ""; CHECK(kapi_dreams_full_favorites(old, sizeof old) && old[0], "判定全收藏");
    kapi_dream_add("第61个", "正文", "x", "calm", "c");
    J("GET", "/api/v1/dreams", NULL, &o); bool all = cJSON_GetArraySize(cJSON_GetObjectItem(o, "items")) == 60, has61 = false;
    cJSON_ArrayForEach(it, cJSON_GetObjectItem(o, "items")) { if (!cJSON_IsTrue(cJSON_GetObjectItem(it, "favorite"))) all = false; if (!strcmp(sget(it, "title"), "第61个")) has61 = true; }
    CHECK(all && !has61 && !strcmp(sget(o, "autoPaused"), "full_favorites"), "60 个收藏齐全、未自动挤掉、autoPaused"); cJSON_Delete(o);
    CHECK(J("POST", "/api/v1/dreams/generate", NULL, &o) == 409 && !strcmp(ecode(o), "full") && !strcmp(sget(cJSON_GetObjectItem(o, "evict"), "id"), old), "409 full + evict 最旧收藏"); cJSON_Delete(o);
    char b[64]; snprintf(b, sizeof b, "{\"evict\":\"%s\"}", old);
    CHECK(J("POST", "/api/v1/dreams/generate", b, &o) == 202 && !strcmp(sget(cJSON_GetObjectItem(o, "task"), "kind"), "dream_generate"), "确认移除后开始生成"); cJSON_Delete(o);
    kapi_dream_add("确认后的新梦", "正文", "x", "calm", "c");
    J("GET", "/api/v1/dreams", NULL, &o); bool gone = true, nw = false;
    cJSON_ArrayForEach(it, cJSON_GetObjectItem(o, "items")) { if (!strcmp(sget(it, "id"), old)) gone = false; if (!strcmp(sget(it, "title"), "确认后的新梦")) nw = true; }
    CHECK(gone && nw && cJSON_GetArraySize(cJSON_GetObjectItem(o, "items")) == 60, "只移除被确认的那一项"); cJSON_Delete(o);
}
static void t_aitest(void)
{
    CASE("2·AI 自检：无 Key / 录音不可用 / 合成失败各自终态，步骤只列实际测过的");
    aitest_t t; aitest_start(&t, AT_CHAT); aitest_abort(&t, 0, "缺少 Key");
    cJSON *o = aitest_json(&t); cJSON *st = cJSON_GetObjectItem(o, "steps");
    CHECK(cJSON_IsFalse(cJSON_GetObjectItem(o, "running")) && cJSON_IsFalse(cJSON_GetObjectItem(o, "ok")) && !strcmp(sget(cJSON_GetArrayItem(st, 0), "s"), "fail") && !strcmp(sget(cJSON_GetArrayItem(st, 1), "s"), "skip"), "无 Key：终态 fail，其后 skip"); cJSON_Delete(o);
    aitest_start(&t, AT_VOICE); aitest_finish_voice(&t, AT_PASS, AT_FAIL, AT_SKIP, "录音不可用", NULL); o = aitest_json(&t); st = cJSON_GetObjectItem(o, "steps");
    CHECK(!cJSON_IsTrue(cJSON_GetObjectItem(o, "ok")) && !strcmp(sget(cJSON_GetArrayItem(st, 1), "s"), "fail") && !strcmp(sget(cJSON_GetArrayItem(st, 2), "s"), "skip") && strstr(sget(cJSON_GetArrayItem(st, 1), "d"), "录音"), "录音不可用：识别 fail、合成 skip"); cJSON_Delete(o);
    aitest_start(&t, AT_VOICE); aitest_finish_voice(&t, AT_PASS, AT_PASS, AT_FAIL, NULL, "HTTP 401"); o = aitest_json(&t); st = cJSON_GetObjectItem(o, "steps");
    CHECK(!strcmp(sget(cJSON_GetArrayItem(st, 1), "s"), "pass") && !strcmp(sget(cJSON_GetArrayItem(st, 2), "s"), "fail") && strstr(sget(cJSON_GetArrayItem(st, 2), "d"), "401"), "合成失败：识别 pass、合成 fail"); cJSON_Delete(o);
}
static void t_health(void)
{
    CASE("2·开机与升级：可选传感器缺失降级确认；数据区只读不确认；界面无响应重启回滚");
    hh_in_t in = {.ui_age_ms = 800, .data_mounted = true, .data_rw_ok = true, .imu_ok = false, .env_ok = true, .rtc_ok = true, .audio_ok = false}; hh_out_t out;
    ota_health_decide(&in, &out); CHECK(out.confirm && !out.reboot && out.degraded == (HH_DEG_IMU | HH_DEG_AUDIO), "传感器缺失：确认 + degraded");
    in.data_rw_ok = false; ota_health_decide(&in, &out); CHECK(!out.confirm && !out.reboot && strstr(out.reason, "不可写"), "数据区只读：不确认（%s）", out.reason);
    in.data_rw_ok = true; in.ui_age_ms = 30000; ota_health_decide(&in, &out); CHECK(!out.confirm && out.reboot && strstr(out.reason, "无响应"), "界面无响应：不确认、重启回滚");
}

/* ====================================================================== §4 工程与边界 */
static int g_rq_step; static uint32_t g_ms;
static int slow_recv(void *ctx, char *b, size_t n) { (void)ctx; g_ms += 2000; if (g_rq_step++ % 2) return KR_TIMEOUT; size_t k = n < 3 ? n : 3; memset(b, 'x', k); return (int)k; }
static int dead_recv(void *ctx, char *b, size_t n) { (void)ctx; (void)b; (void)n; g_ms += 5000; return KR_TIMEOUT; }
static uint32_t ms_now(void) { return g_ms; }
static void t_readbody(void)
{
    CASE("4·管理服务：慢读有总时限，连续读超时有上限，不分配内存");
    char buf[64]; g_ms = 0; g_rq_step = 0;
    CHECK(kr_read_body(slow_recv, NULL, ms_now, buf, 9, 15000, 3) == 9, "慢但在时限内：读完");
    g_ms = 0; g_rq_step = 0; CHECK(kr_read_body(slow_recv, NULL, ms_now, buf, 64, 15000, 3) == -2, "总时限 15 秒到 → -2");
    g_ms = 0; CHECK(kr_read_body(dead_recv, NULL, NULL, buf, 8, 15000, 3) == -2, "连续 4 次读超时 → -2");
}
static void t_b64(void)
{
    CASE("4·严格检查封装解码（Base64）");
    uint8_t o[16];
    CHECK(kc_b64dec("AQIDBP8=", o, 16) == 5 && kc_b64dec("AQIDBP8", o, 16) == 5 && kc_b64dec("-_8", o, 16) == 2, "合法：带 / 不带 =、URL 字母表");
    CHECK(kc_b64dec("AQIDBP9=", o, 16) < 0, "非规范尾位拒绝");
    CHECK(kc_b64dec("AQ=DBP8=", o, 16) < 0 && kc_b64dec("AQIDBP8==", o, 16) < 0 && kc_b64dec("AQIDB", o, 16) < 0 && kc_b64dec("AQ ID", o, 16) < 0 && kc_b64dec("AQ===", o, 16) < 0, "中间 =、多余 =、长度余 1、空白一律拒绝");
    CHECK(kc_b64dec("AQIDBP8=", o, 4) < 0, "缓冲不够拒绝");
}

/* ====================================================================== §3.5 / §5 配对、权限与敏感操作 */
static void t_pairing(void)
{
    CASE("5·无随机源拒绝开启配对");
    fresh("pair"); g_now = T0;
    g_rng = false; cJSON *o; CHECK(J("POST", "/api/v1/pair/start", "{\"clientId\":\"pair-cli-0001\"}", &o) == 503 && !strcmp(ecode(o), "no_entropy"), "503 no_entropy"); cJSON_Delete(o); g_rng = true;
    CASE("5·首次配对不需要窗口；已有手机后窗口外拒绝，机身开窗口后可配第二部");
    CHECK(pair("pair-cli-0001"), "第一部");
    char first[96]; snprintf(first, sizeof first, "%s", g_auth);
    CHECK(J("POST", "/api/v1/pair/start", "{\"clientId\":\"pair-cli-0002\"}", &o) == 403 && !strcmp(ecode(o), "pairing_closed"), "窗口外 403"); cJSON_Delete(o);
    kapi_pair_window_open(180); CHECK(kapi_pair_window_is_open() && kapi_pair_window_left() == 180, "机身打开 3 分钟");
    CHECK(pair("pair-cli-0002"), "窗口内第二部配对成功"); CHECK(!kapi_pair_window_is_open(), "配对成功后窗口关闭");
    kapi_pair_window_open(180); g_now += 181; CHECK(!kapi_pair_window_is_open(), "3 分钟到期自动关闭");
    CASE("5·失败累计：每会话 5 次锁；全局 10 分钟 10 次 → 15 分钟内全部 423 + retryAfter");
    kapi_pair_window_open(180);
    for (int s = 0; s < 2; s++) {
        char cid[32]; snprintf(cid, sizeof cid, "brute-cli-%04d", s); char b[80]; snprintf(b, sizeof b, "{\"clientId\":\"%s\"}", cid);
        CHECK(J("POST", "/api/v1/pair/start", b, NULL) == 200, "第 %d 次会话开始", s + 1);
        for (int i = 0; i < 4; i++) CHECK(wrong_finish(cid), "错码 401");
        char bb[200]; snprintf(bb, sizeof bb, "{\"clientId\":\"%s\",\"proof\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\"}", cid);
        CHECK(J("POST", "/api/v1/pair/finish", bb, &o) == 423, "第 5 次 → 423"); cJSON_Delete(o);
        g_now += 11;
    }
    CHECK(J("POST", "/api/v1/pair/start", "{\"clientId\":\"brute-cli-9999\"}", &o) == 423 && nget(o, "retryAfter") > 800, "全局锁定 423 + retryAfter"); cJSON_Delete(o);
    g_now += 15 * 60 + 1; kapi_pair_window_open(180); CHECK(J("POST", "/api/v1/pair/start", "{\"clientId\":\"brute-cli-9999\"}", NULL) == 200, "15 分钟后解锁");
    CASE("5·令牌不进 URL；撤销后立即失效");
    snprintf(g_auth, sizeof g_auth, "%s", first);
    char tq[120]; snprintf(tq, sizeof tq, "token=%s", first + 7); char keep[96]; snprintf(keep, sizeof keep, "%s", g_auth); g_auth[0] = 0;
    CHECK(call("GET", "/api/v1/settings", tq, NULL, 0, false, NULL, NULL) == 401, "?token= 在普通接口无效"); snprintf(g_auth, sizeof g_auth, "%s", keep);
    CHECK(kapi_token_ok(first) && kapi_token_ok(first + 7), "WebSocket 握手可用 Bearer / 令牌");
    CHECK(J("DELETE", "/api/v1/clients/pair-cli-0002", NULL, &o) == 200 && cJSON_IsTrue(cJSON_GetObjectItem(o, "revoked")), "撤销第二部 → revoked:true"); cJSON_Delete(o);
    CHECK(J("DELETE", "/api/v1/pair", NULL, NULL) == 200, "自己解除"); CHECK(!kapi_token_ok(first) && J("GET", "/api/v1/settings", NULL, NULL) == 401, "撤销后 401（WebSocket 由宿主 1 秒内据 kapi_token_ok 关闭）");
}
static void t_confirm(void)
{
    CASE("3.5/5·恢复出厂：旧客户端 428（不会先忘记设备）；1.1 机身确认 → 运行 → 核对失败报 failed；重启后 lastReset");
    fresh("confirm"); g_now = T0; CHECK(pair("confirm-cli-01"), "配对");
    cJSON *o; int st = J("POST", "/api/v1/factory-reset", "{\"confirm\":\"factory-reset\"}", &o);
    CHECK(st == 428 && ecode(o) && !strcmp(ecode(o), "confirm_required"), "旧客户端 428（响应是合法 JSON）"); cJSON_Delete(o);
    CHECK(J11("POST", "/api/v1/factory-reset", "{\"confirm\":\"factory-reset\"}", &o) == 202 && !strcmp(sget(cJSON_GetObjectItem(o, "task"), "state"), "awaiting_confirm"), "202 等确认"); cJSON_Delete(o);
    CHECK(g_factory_calls == 0, "未确认不执行");
    kapi_confirm(kapi_debug_pending_confirm(), true); CHECK(g_factory_calls == 1, "机身确认后执行");
    kapi_task_done("factory_reset", false, "io_error", "清除后核对未通过", NULL);
    J("GET", "/api/v1/tasks", NULL, &o); CHECK(!strcmp(sget(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "items"), 0), "state"), "failed"), "核对失败 → failed"); cJSON_Delete(o);
    s_i32("x_freset", 1); s_i32("x_frts", (int32_t)g_now);   /* hal_factory_reset 成功时写的记录 */
    kapi_init(&HOST); g_auth[0] = 0;
    J("GET", "/api/v1/hello", NULL, &o); CHECK(!strcmp(sget(cJSON_GetObjectItem(o, "lastReset"), "state"), "done") && nget(cJSON_GetObjectItem(o, "lastReset"), "ts") == (double)g_now, "重启后 hello.lastReset=done"); cJSON_Delete(o);
    kapi_pair_window_open(180);   /* 假宿主的恢复出厂没真清配对（真机清 NVS 与 /data）；这里只验证 lastReset 在下一次配对成功后清除 */
    CHECK(pair("confirm-cli-02"), "重新配对"); J("GET", "/api/v1/hello", NULL, &o); CHECK(cJSON_IsNull(cJSON_GetObjectItem(o, "lastReset")), "配对成功后清除 lastReset"); cJSON_Delete(o);
    CASE("5·清空记忆：60 秒无操作 → expired，星星不动");
    kapi_star_add("留着", "x", NULL, 1, "t", NULL, "kept");
    CHECK(call("DELETE", "/api/v1/stars", NULL, NULL, 0, true, "clear-all", &o) == 202, "等确认"); const char *tv = sget(cJSON_GetObjectItem(o, "task"), "id"); char tid[16]; snprintf(tid, sizeof tid, "%s", tv ? tv : "none"); cJSON_Delete(o);
    g_now += 61; kapi_tick(); char p[48]; snprintf(p, sizeof p, "/api/v1/tasks/%s", tid);
    J("GET", p, NULL, &o); CHECK(!strcmp(sget(cJSON_GetObjectItem(o, "task"), "state"), "expired"), "expired"); cJSON_Delete(o);
    J("GET", "/api/v1/stars", NULL, &o); CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(o, "items")) == 1, "星星仍在"); cJSON_Delete(o);
    CASE("5·OTA：旧客户端在验签前 428，不擦写分区");
    CHECK(J("POST", "/api/v1/ota/begin", "{\"board\":\"esp32c5-touch-lcd-2.8\",\"version\":\"r99.0\",\"size\":10,\"sha256\":\"0000000000000000000000000000000000000000000000000000000000000000\",\"sig\":\"AAAAAAAAAAAAAAAAAAAA\"}", &o) == 428, "428"); cJSON_Delete(o);
    CASE("4·事件序号回卷：since 大于当前 → reset + boot，App 全量对账");
    char *e = kapi_events_json(999999); o = cJSON_Parse(e); free(e);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(o, "reset")) && !strcmp(sget(o, "boot"), kapi_boot_id()), "reset:true"); cJSON_Delete(o);
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    mkdir("build-host", 0755); mkdir("build-host/r41", 0755);
    t_kcall(); t_readbody(); t_b64(); t_health(); t_aitest(); t_extract(); t_draw_order(); t_calendar(); t_alarm();
    t_notes(); t_corrupt(); t_restore(); t_dream_star(); t_dreams_full(); t_pairing(); t_confirm();
    printf("r4.1 验收：通过 %d 项，失败 %d 项\n", passes, fails);
    return fails ? 1 : 0;
}
