/* 设备管理协议 v1 主机测试：
 *   1) 密码学向量（SHA-256 / HMAC / PBKDF2 / ks1）与基础单元；
 *   2) 用假宿主（内存 NVS、目录 build-host/apidata）起 HTTP 服务，由 tests/run_tests.sh 调 kobi-protocol/api_conformance.py
 *      对它和 mock_server.py 各跑一遍同一套用例（正常、异常、鉴权），再比较两份记录。
 * 用法：test_api_dbg unit | test_api_dbg serve <端口> <数据目录> */
#include "kapi.h"
#include "kobi_r3.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>

static int fails, passes;
#define CHECK(c, ...) do { if (c) passes++; else { fails++; printf("  ✗ " __VA_ARGS__); printf("\n"); } } while (0)

/* ---- 内存 NVS ---- */
#define KVN 256
static struct { char k[16]; char *s; int32_t i; bool is_s, used; } KV[KVN];
static int kfind(const char *k) { for (int i = 0; i < KVN; i++) if (KV[i].used && !strcmp(KV[i].k, k)) return i; return -1; }
static int kslot(const char *k) { int i = kfind(k); if (i >= 0) return i; for (i = 0; i < KVN; i++) if (!KV[i].used) { KV[i].used = true; snprintf(KV[i].k, 16, "%s", k); return i; } return 0; }
static bool g_str(const char *k, char *o, size_t c) { int i = kfind(k); if (i < 0 || !KV[i].is_s) return false; snprintf(o, c, "%s", KV[i].s); return true; }
static void s_str(const char *k, const char *v) { int i = kslot(k); free(KV[i].s); KV[i].s = strdup(v); KV[i].is_s = true; }
static int32_t g_i32(const char *k, int32_t d) { int i = kfind(k); return i >= 0 && !KV[i].is_s ? KV[i].i : d; }
static void s_i32(const char *k, int32_t v) { int i = kslot(k); KV[i].i = v; KV[i].is_s = false; }
static const kv_backend_t KVB = {g_str, s_str, g_i32, s_i32, NULL, NULL};

static kobi_settings_t g_set; static kapi_ext_t g_ext; static char g_dir[256];
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static void lk(void) { pthread_mutex_lock(&g_mu); } static void ulk(void) { pthread_mutex_unlock(&g_mu); }
static int64_t f_now(void) { return (int64_t)time(NULL); }
static void f_lt(struct tm *t) { time_t n = time(NULL); localtime_r(&n, t); }
static void f_rand(uint8_t *b, size_t n) { static FILE *f; if (!f) f = fopen("/dev/urandom", "rb"); if (!f || fread(b, 1, n, f) != n) for (size_t i = 0; i < n; i++) b[i] = (uint8_t)rand(); }
static const char *f_dir(void) { return g_dir; }
static char s_applied[256];
static void f_apply(const char *g) { strncat(s_applied, g, sizeof s_applied - strlen(s_applied) - 2); strcat(s_applied, ","); }
static void f_info(cJSON *o) { cJSON_AddStringToObject(o, "fw", KOBI_FW_VERSION); cJSON_AddStringToObject(o, "board", KOBI_BOARD_ID); cJSON_AddStringToObject(o, "model", "Kobi One"); cJSON_AddStringToObject(o, "sn", "KB-HOST01"); cJSON_AddStringToObject(o, "name", g_set.kobi_name); }
static void f_status(cJSON *o)
{
    cJSON_AddTrueToObject(o, "online"); cJSON *b = cJSON_AddObjectToObject(o, "battery"); cJSON_AddNullToObject(b, "pct"); cJSON_AddNullToObject(b, "charging");
    cJSON *c = cJSON_AddObjectToObject(o, "conn"); cJSON_AddStringToObject(c, "wifi", "connected"); cJSON_AddStringToObject(c, "ssid", "Host"); cJSON_AddNumberToObject(c, "rssi", -40); cJSON_AddStringToObject(c, "ip", "127.0.0.1");
    cJSON_AddStringToObject(o, "expression", "calm"); cJSON_AddStringToObject(o, "screen", "on"); cJSON_AddStringToObject(o, "page", "desk"); cJSON_AddStringToObject(o, "voice", "idle"); cJSON_AddNullToObject(o, "alarmRinging"); cJSON_AddNumberToObject(o, "time", (double)time(NULL));
}
static void f_storage(cJSON *o) { cJSON_AddNumberToObject(o, "total", 12451840); cJSON_AddNumberToObject(o, "used", 1048576); cJSON_AddNumberToObject(o, "free", 12451840 - 1048576); cJSON_AddFalseToObject(o, "readonly"); cJSON_AddObjectToObject(o, "parts"); }
static void f_wifi(cJSON *o) { cJSON_AddTrueToObject(o, "on"); cJSON *c = cJSON_AddObjectToObject(o, "current"); cJSON_AddStringToObject(c, "state", "connected"); cJSON_AddStringToObject(c, "ssid", "Host"); cJSON_AddNumberToObject(c, "rssi", -40); cJSON_AddStringToObject(c, "ip", "127.0.0.1"); cJSON_AddArrayToObject(o, "saved"); }
static char s_wifi_pass[80];
static void f_wconn(const char *ssid, const char *pass) { (void)ssid; snprintf(s_wifi_pass, sizeof s_wifi_pass, "%s", pass); }
static bool s_st_run;
static int f_st_start(void) { s_st_run = false; return 0; }
static void f_st_get(cJSON *o) { cJSON_AddBoolToObject(o, "running", s_st_run); cJSON_AddNumberToObject(o, "ts", (double)time(NULL)); cJSON_AddArrayToObject(o, "items"); }
static void f_weather(cJSON *o) { (void)o; }
static int f_extract(void) { return 409; }
static int f_dream(void) { return 409; }
static bool f_notify(const char *a, const char *t, const char *x, bool b) { (void)a; (void)t; (void)x; return b; }
static bool f_stop(void) { return false; }

static kapi_host_t HOST = {
    .now = f_now, .localtime = f_lt, .random = f_rand, .kv = &KVB, .data_dir = f_dir, .set = &g_set, .ext = &g_ext, .apply = f_apply,
    .info = f_info, .status = f_status, .storage = f_storage, .wifi_get = f_wifi, .wifi_connect = f_wconn,
    .selftest_start = f_st_start, .selftest_get = f_st_get, .weather_get = f_weather, .memory_extract = f_extract, .dream_generate = f_dream,
    .notify = f_notify, .alarm_stop = f_stop,
};

static void hex(const uint8_t *d, int n, char *o) { for (int i = 0; i < n; i++) sprintf(o + 2 * i, "%02x", d[i]); }
static void unit(void)
{
    uint8_t d[32]; char h[80];
    kc_sha256("abc", 3, d); hex(d, 32, h); CHECK(!strcmp(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "sha256(abc) %s", h);
    kc_hmac((const uint8_t *)"key", 3, "The quick brown fox jumps over the lazy dog", 43, d); hex(d, 32, h);
    CHECK(!strcmp(h, "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8"), "hmac %s", h);
    kc_pbkdf2("password", (const uint8_t *)"salt", 4, 4096, d); hex(d, 32, h);
    CHECK(!strcmp(h, "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a"), "pbkdf2 %s", h);
    uint8_t key[32]; for (int i = 0; i < 32; i++) key[i] = (uint8_t)i;
    cJSON *s = kc_seal(key, "sk-测试密钥-0123456789-0123456789-0123456789"); char *u = kc_unseal(key, s);
    CHECK(u && !strcmp(u, "sk-测试密钥-0123456789-0123456789-0123456789"), "ks1 往返"); free(u);
    key[0] ^= 1; CHECK(kc_unseal(key, s) == NULL, "ks1 错 key 拒绝"); cJSON_Delete(s);
    char b[64]; uint8_t raw[5] = {1, 2, 3, 4, 255}, back[8];
    kc_b64enc(raw, 5, b, sizeof b, false); CHECK(!strcmp(b, "AQIDBP8="), "b64 %s", b);
    CHECK(kc_b64dec(b, back, sizeof back) == 5 && !memcmp(back, raw, 5), "b64dec");
    kc_b64enc(raw, 5, b, sizeof b, true); CHECK(!strcmp(b, "AQIDBP8"), "b64url %s", b);
    CHECK(kc_crc32(0, "123456789", 9) == 0xCBF43926u, "crc32 标准值");
    int m; CHECK(kapi_hhmm("07:30", &m) && m == 450 && !kapi_hhmm("24:00", NULL) && !kapi_hhmm("7:30", NULL), "hhmm");
    CHECK(kapi_in_window("22:30", "07:30", 23 * 60) && kapi_in_window("22:30", "07:30", 60) && !kapi_in_window("22:30", "07:30", 12 * 60), "跨夜时段");
    /* NVS 迁移：旧设备没有 x_* 键 → 默认值；越界值回默认 */
    kapi_ext_t x; s_i32("x_anim", 999); s_i32("x_tz", 42); s_str("x_nfrom", "99:99"); kapi_ext_load(&x, &KVB);
    CHECK(x.anim_speed == 100 && x.tz_idx == 0 && !strcmp(x.night_from, "23:00") && x.wall_lift == 30, "ext 迁移与越界回默认");
    memset(KV, 0, sizeof KV);
}

int main(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "unit")) { unit(); printf("api unit: %d passed, %d failed\n", passes, fails); return fails ? 1 : 0; }
    if (argc >= 4 && !strcmp(argv[1], "serve")) {
        snprintf(g_dir, sizeof g_dir, "%s", argv[3]); mkdir(g_dir, 0755); char cd[300]; snprintf(cd, sizeof cd, "%s/chats", g_dir); mkdir(cd, 0755);
        if (getenv("KAPI_DBG")) fprintf(stderr, "a\n");
        kobi_settings_load(&g_set, &KVB); if (getenv("KAPI_DBG")) fprintf(stderr, "b\n");
        kapi_ext_load(&g_ext, &KVB); if (getenv("KAPI_DBG")) fprintf(stderr, "c\n");
        kapi_init(&HOST); if (getenv("KAPI_DBG")) fprintf(stderr, "d\n");
        extern bool kapi_http_start(int port, void (*lock)(void), void (*unlock)(void));
        if (!kapi_http_start(atoi(argv[2]), lk, ulk)) return 1;
        printf("READY\n"); fflush(stdout);
        for (;;) { sleep(1); lk(); kapi_tick(); ulk(); }
    }
    printf("用法：%s unit | serve <端口> <数据目录>\n", argv[0]); return 2;
}
