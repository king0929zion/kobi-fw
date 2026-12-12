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
#include <math.h>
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
static bool f_rng_ok(void) { return true; }
static bool f_prov_done(void) { return false; }   /* r4.3.1：主机端没有热点（与 mock / 模拟器一致：apOpen=false） */

/* r4.3：对话记录（serve 用；三方一致性里 /chats 与模拟器、mock 同样可用） */
#include "kobi_core.h"
static chatlog_t g_cl;
static chatlog_t *f_chatlog(void) { return &g_cl; }
static kapi_host_t HOST = {
    .now = f_now, .localtime = f_lt, .random = f_rand, .kv = &KVB, .data_dir = f_dir, .set = &g_set, .ext = &g_ext, .apply = f_apply,
    .info = f_info, .status = f_status, .storage = f_storage, .wifi_get = f_wifi, .wifi_connect = f_wconn,
    .selftest_start = f_st_start, .selftest_get = f_st_get, .weather_get = f_weather, .memory_extract = f_extract, .dream_generate = f_dream,
    .notify = f_notify, .alarm_stop = f_stop, .rng_ok = f_rng_ok, .chatlog = f_chatlog, .wifi_prov_done = f_prov_done,
};


/* ---- NVS 升级迁移：r2 / r3 / r3.1 / r3.2 四个版本的真实键集 fixture（tests/data/nvs/ 下的 .kv）----
 * 每个 fixture：迁移前后所有旧键原样保留（值不变，除下面写明的档位对齐）；读到 g_set 的值与旧值一致；
 * 缺的键（旧版没有）取默认；时区换算到 x_tz；写 x_schema；二次迁移不动；越界值回默认。 */
typedef struct { char t; char k[16]; char v[96]; } fx_t;
static int fx_load(const char *path, fx_t *out, int cap)
{
    FILE *f = fopen(path, "r"); if (!f) return -1;
    char line[160]; int n = 0;
    while (fgets(line, sizeof line, f) && n < cap) {
        if (line[0] == '#' || line[0] == '\n') continue;
        line[strcspn(line, "\n")] = 0;
        char *k = line + 2, *v = strchr(k, ' '); if (!v) continue; *v++ = 0;
        out[n].t = line[0]; snprintf(out[n].k, sizeof out[n].k, "%s", k); snprintf(out[n].v, sizeof out[n].v, "%s", v); n++;
    }
    fclose(f); return n;
}
static void kv_reset(void) { for (int i = 0; i < KVN; i++) { if (KV[i].is_s) free(KV[i].s); } memset(KV, 0, sizeof KV); }
static int kv_count(void) { int n = 0; for (int i = 0; i < KVN; i++) n += KV[i].used; return n; }
static const char *fxv(const fx_t *fx, int n, const char *k) { for (int i = 0; i < n; i++) if (!strcmp(fx[i].k, k)) return fx[i].v; return NULL; }
static int fxi(const fx_t *fx, int n, const char *k, int d) { const char *v = fxv(fx, n, k); return v ? atoi(v) : d; }
static void migrate_one(const char *name, int expect_keys, int expect_tz_idx, int expect_idle, int expect_maxtok)
{
    char path[96]; snprintf(path, sizeof path, "tests/data/nvs/%s.kv", name);
    fx_t fx[64]; int n = fx_load(path, fx, 64);
    CHECK(n == expect_keys, "%s fixture 键数 %d（应为 %d）", name, n, expect_keys);
    if (n <= 0) return;
    kv_reset();
    for (int i = 0; i < n; i++) { if (fx[i].t == 's') s_str(fx[i].k, fx[i].v); else s_i32(fx[i].k, atoi(fx[i].v)); }
    kobi_settings_t s; kapi_ext_t x, d; kapi_ext_defaults(&d);
    kobi_settings_load(&s, &KVB); kapi_ext_load(&x, &KVB);
    int from = kapi_migrate(&s, &x, &KVB);
    CHECK(from == 0 && g_i32("x_schema", 0) == KAPI_SCHEMA, "%s 迁移：from=%d，x_schema=%d", name, from, g_i32("x_schema", 0));
    /* 1) 旧键全部还在、值不变（idle_off / max_tok 按协议档位对齐属预期变化） */
    int bad = 0;
    for (int i = 0; i < n; i++) {
        char sv[128];
        if (fx[i].t == 's') { if (!g_str(fx[i].k, sv, sizeof sv) || strcmp(sv, fx[i].v)) { bad++; printf("    %s: 字符串键 %s 变了\n", name, fx[i].k); } }
        else {
            int want = atoi(fx[i].v);
            if (!strcmp(fx[i].k, "idle_off")) want = expect_idle;
            if (!strcmp(fx[i].k, "max_tok")) want = expect_maxtok;
            if (kfind(fx[i].k) < 0 || g_i32(fx[i].k, -12345) != want) { bad++; printf("    %s: 整数键 %s = %d（应 %d）\n", name, fx[i].k, g_i32(fx[i].k, -12345), want); }
        }
    }
    CHECK(bad == 0, "%s 旧键保数据（%d 处不符）", name, bad);
    /* 2) 读到内存里的值与旧数据一致 */
    CHECK(s.theme == fxi(fx, n, "theme", 0) && s.brightness == fxi(fx, n, "bright", 100) && s.volume == fxi(fx, n, "vol", 60) && s.shape == fxi(fx, n, "shape", 0)
          && s.personality == fxi(fx, n, "persona", 1) && s.voice == fxi(fx, n, "voice", 0) && s.lang == fxi(fx, n, "lang", 0) && s.dnd == (fxi(fx, n, "dnd", 0) != 0)
          && s.bt_on == (fxi(fx, n, "bt", 0) != 0) && s.ltm_on == (fxi(fx, n, "ltm", 1) != 0) && !strcmp(s.kobi_name, fxv(fx, n, "kname"))
          && !strcmp(s.city, fxv(fx, n, "city")) && !strcmp(s.ai_model, fxv(fx, n, "ai_model")) && !strcmp(s.ai_base, fxv(fx, n, "ai_base"))
          && (int)(s.city_lat * 1e5f + (s.city_lat >= 0 ? .5f : -.5f)) == fxi(fx, n, "city_lat", 0), "%s 设置值保留", name);
    CHECK(s.idle_off_s == expect_idle && s.max_tokens == expect_maxtok, "%s 熄屏 %d / maxTokens %d 对齐协议档位", name, s.idle_off_s, s.max_tokens);
    if (fxv(fx, n, "ai_key")) CHECK(!strcmp(s.ai_key, fxv(fx, n, "ai_key")), "%s 旧 NVS 里的 Key 能读出（交给 ai.json 迁移）", name);
    /* 3) 缺键取默认 */
    kobi_settings_t sd; kobi_settings_defaults(&sd);
    if (!fxv(fx, n, "ctx_b")) CHECK(s.ctx_budget == sd.ctx_budget && s.ui_lang == sd.ui_lang && s.dnd_alarm == sd.dnd_alarm && s.deco == sd.deco, "%s 缺键（r3 新增）取默认", name);
    CHECK(x.font_size == d.font_size && x.unit == d.unit && x.hour12 == d.hour12 && x.ntp == d.ntp && x.tts_speed == d.tts_speed && x.remind_way == d.remind_way
          && x.anim_speed == d.anim_speed && x.sleep_idle_min == d.sleep_idle_min && !strcmp(x.night_from, d.night_from), "%s r4.0 新键取默认", name);
    /* 4) 时区：旧固定偏移换算成 x_tz，开机套用后 g_set.tz 不变 */
    CHECK(x.tz_idx == expect_tz_idx && g_i32("x_tz", -1) == expect_tz_idx && KAPI_TZ_MIN[x.tz_idx] == s.tz, "%s 时区 tz=%d → x_tz=%d（应 %d）", name, s.tz, x.tz_idx, expect_tz_idx);
    /* 5) 重启再读：与迁移后一致；二次迁移不动 */
    kobi_settings_t s2; kapi_ext_t x2; kobi_settings_load(&s2, &KVB); kapi_ext_load(&x2, &KVB);
    int keys = kv_count(); CHECK(kapi_migrate(&s2, &x2, &KVB) == KAPI_SCHEMA && kv_count() == keys, "%s 二次迁移幂等", name);
    CHECK(!memcmp(&s2, &s, sizeof s) || (s2.tz == s.tz && s2.idle_off_s == s.idle_off_s && !strcmp(s2.kobi_name, s.kobi_name)), "%s 重启后设置一致", name);
    CHECK(x2.tz_idx == x.tz_idx && x2.font_size == x.font_size, "%s 重启后新设置一致", name);
    kobi_settings_save(&s2, &KVB);   /* 整表保存一次（设备上任一设置改动都会走到）：经纬度不能因浮点截断漂移 */
    CHECK(g_i32("city_lat", 0) == fxi(fx, n, "city_lat", 0) && g_i32("city_lon", 0) == fxi(fx, n, "city_lon", 0), "%s 经纬度往返无损（%d,%d）", name, g_i32("city_lat", 0), g_i32("city_lon", 0));
    /* 6) 越界回默认（NVS 损坏）：旧键与新键各挑几个 */
    s_i32("bright", 500); s_i32("theme", 7); s_i32("lang", 9); s_i32("vol", -3); s_i32("tz", 9999); s_i32("dnd", 5); s_i32("idle_off", 3);
    s_i32("x_unit", 5); s_i32("x_h12", -1); s_i32("x_ntp", 3); s_i32("x_font", 9); s_i32("x_tspeed", 200); s_i32("x_rway", 9); s_i32("x_tz", 77);
    kobi_settings_t s3; kapi_ext_t x3; kobi_settings_load(&s3, &KVB); kapi_ext_load(&x3, &KVB);
    CHECK(s3.brightness == sd.brightness && s3.theme == sd.theme && s3.lang == sd.lang && s3.volume == sd.volume && s3.tz == sd.tz && s3.dnd == sd.dnd && s3.idle_off_s == sd.idle_off_s,
          "%s 旧键越界回默认（亮度 %d 主题 %d 语言 %d 音量 %d tz %d）", name, s3.brightness, s3.theme, s3.lang, s3.volume, s3.tz);
    CHECK(x3.unit == d.unit && x3.hour12 == d.hour12 && x3.ntp == d.ntp && x3.font_size == d.font_size && x3.tts_speed == d.tts_speed && x3.remind_way == d.remind_way && x3.tz_idx == d.tz_idx,
          "%s 新键越界回默认（unit %d hour12 %d ntp %d font %d speed %d way %d）", name, x3.unit, x3.hour12, x3.ntp, x3.font_size, x3.tts_speed, x3.remind_way);
    kv_reset();
}
/* ---- r4.0 五项设置的纯逻辑 ---- */
static void settings_logic(void)
{
    /* 字号：s/m/l/xl = 正文 12/13/15/16，用户气泡 11/12/13/15；m 与 r3 相同（正文 r13、气泡 r12）；越界按 m */
    static const int B[4] = {12, 13, 15, 16}, U[4] = {11, 12, 13, 15};
    int okf = 1; for (int i = 0; i < 4; i++) okf &= kapi_font_px(i, KAPI_FONT_BODY) == B[i] && kapi_font_px(i, KAPI_FONT_BUBBLE) == U[i];
    CHECK(okf && kapi_font_px(1, KAPI_FONT_BODY) == 13 && kapi_font_px(1, KAPI_FONT_BUBBLE) == 12, "字号映射");
    CHECK(kapi_font_px(9, KAPI_FONT_BODY) == 13 && kapi_font_px(-1, KAPI_FONT_BUBBLE) == 12, "字号越界按 m");
    /* 提醒方式：both → 表情 + 提示音；face → 只表情；sound → 只提示音；越界按 both */
    CHECK(kapi_remind_face(0) && kapi_remind_sound(0), "both");
    CHECK(kapi_remind_face(1) && !kapi_remind_sound(1), "face");
    CHECK(!kapi_remind_face(2) && kapi_remind_sound(2), "sound");
    CHECK(kapi_remind_face(7) && kapi_remind_sound(-1), "越界按 both");
    /* 温度单位：摄氏四舍五入；华氏先换算再四舍五入 */
    CHECK(kapi_temp_round(21.4f, 0) == 21 && kapi_temp_round(21.5f, 0) == 22 && kapi_temp_round(-2.5f, 0) == -3 && kapi_temp_round(-0.4f, 0) == 0, "摄氏取整");
    CHECK(kapi_temp_round(0, 1) == 32 && kapi_temp_round(100, 1) == 212 && kapi_temp_round(-40, 1) == -40 && kapi_temp_round(37, 1) == 99, "华氏端点（37°C=98.6→99）");
    CHECK(kapi_temp_round(21.5f, 1) == 71 && kapi_temp_round(-17.8f, 1) == 0 && kapi_temp_round(23.6f, 1) == 74, "华氏：先换算再取整（21.5→70.7→71；−17.8→−0.04→0）");
    CHECK(fabsf(kapi_temp_conv(22.4f, 1) - 72.32f) < 1e-3f && kapi_temp_conv(22.4f, 0) == 22.4f, "室内一位小数换算");
    /* 设置表：协议取值 ↔ 内部值 */
    kapi_ext_t d; kapi_ext_defaults(&d);
    CHECK(d.font_size == 1 && d.ntp && d.tts_speed == 50 && d.remind_way == 0 && d.unit == 0, "五项默认值：m / 开 / 50 / both / c");
}
static void migrate_fixtures(void)
{
    migrate_one("r2", 26, 0, 60, 0);        /* r2 没有 tz：默认北京 */
    migrate_one("r3", 39, 1, 300, 512);     /* UTC+9 → Asia/Tokyo */
    migrate_one("r3.1", 39, 7, 60, 0);      /* UTC−5 → America/New_York；熄屏 45s 对齐到 60s（等距取长） */
    migrate_one("r3.2", 39, 5, 0, 1024);    /* UTC+0 → Europe/London；maxTokens 1000 对齐 1024；熄屏 0=从不 */
    /* 全新设备：没有任何键 */
    kv_reset(); kobi_settings_t s; kapi_ext_t x; kobi_settings_load(&s, &KVB); kapi_ext_load(&x, &KVB);
    CHECK(kapi_migrate(&s, &x, &KVB) == 0 && g_i32("x_schema", 0) == KAPI_SCHEMA && x.tz_idx == 0 && s.tz == 480, "全新设备写 schema、默认北京");
    kv_reset();
}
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
    kv_reset();
    migrate_fixtures();
    settings_logic();
}

int main(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "unit")) { unit(); printf("api unit: %d passed, %d failed\n", passes, fails); return fails ? 1 : 0; }
    if (argc >= 4 && !strcmp(argv[1], "serve")) {
        snprintf(g_dir, sizeof g_dir, "%s", argv[3]); mkdir(g_dir, 0755); char cd[300]; snprintf(cd, sizeof cd, "%s/chats", g_dir); mkdir(cd, 0755);
        if (getenv("KAPI_DBG")) fprintf(stderr, "a\n");
        kobi_settings_load(&g_set, &KVB); if (getenv("KAPI_DBG")) fprintf(stderr, "b\n");
        kapi_ext_load(&g_ext, &KVB); if (getenv("KAPI_DBG")) fprintf(stderr, "c\n");
        cl_init(&g_cl); kapi_init(&HOST); if (getenv("KAPI_DBG")) fprintf(stderr, "d\n");
        extern bool kapi_http_start(int port, void (*lock)(void), void (*unlock)(void));
        if (!kapi_http_start(atoi(argv[2]), lk, ulk)) return 1;
        printf("READY\n"); fflush(stdout);
        for (;;) { sleep(1); lk(); kapi_tick(); ulk(); }
    }
    if (argc >= 3 && !strcmp(argv[1], "schcheck")) {   /* 用设备的 sch_parse 读日程文件：打印 {"valid":n,"bad":m,"ids":[…]}（tests/host_calendar_format.py 用） */
        FILE *f = fopen(argv[2], "rb"); if (!f) { printf("{\"valid\":-1}\n"); return 1; }
        static char buf[262144]; size_t n = fread(buf, 1, sizeof buf - 1, f); fclose(f); buf[n] = 0;
        static sch_ev_t e[SCH_MAX]; char *bad = NULL; int nb = 0; int v = sch_parse(buf, e, SCH_MAX, &bad, &nb);
        printf("{\"valid\":%d,\"bad\":%d,\"ids\":[", v, nb);
        for (int i = 0; i < v; i++) printf("%s%d", i ? "," : "", e[i].id);
        printf("],\"ev\":[");
        for (int i = 0; i < v; i++) printf("%s[%d,%d,%d,%d,%d,%d,%d]", i ? "," : "", e[i].y, e[i].m, e[i].d, e[i].hh, e[i].mm, e[i].remind, e[i].repeat);
        printf("]}\n"); free(bad); return 0;
    }
    printf("用法：%s unit | serve <端口> <数据目录> | schcheck <events.json>\n", argv[0]); return 2;
}
