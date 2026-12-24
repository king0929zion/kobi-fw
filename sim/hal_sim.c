/* 模拟器平台层：只用于主机截图自查。数据为模拟器固定样本（不进入固件）。 */
#include "kprov.h"
#include "cJSON.h"
#include "kobi_hal.h"
#include "kobi_core.h"
#include "lvgl.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <pthread.h>

/* ---------- KV（内存） ---------- */
typedef struct { char k[32]; char v[3300]; } ent_t;   /* r4.0：人设提示词最长 800 字；协议新增设置键 */
static ent_t E[256]; static int NE;
static ent_t *fnd(const char *k) { for (int i = 0; i < NE; i++) if (!strcmp(E[i].k, k)) return &E[i]; return NULL; }
bool hal_kv_get_str(const char *k, char *o, size_t c) { ent_t *e = fnd(k); if (!e) return false; snprintf(o, c, "%s", e->v); return true; }
void hal_kv_set_str(const char *k, const char *v) { ent_t *e = fnd(k); if (!e && NE < 256) { e = &E[NE++]; snprintf(e->k, 32, "%s", k); } if (e) snprintf(e->v, sizeof e->v, "%s", v); }
bool sim_life_fail_nvs;
bool hal_kv_set_str_checked(const char *k, const char *v)
{
    if (sim_life_fail_nvs) return false;
    hal_kv_set_str(k, v); return fnd(k) != NULL;
}
int32_t hal_kv_get_i32(const char *k, int32_t d) { ent_t *e = fnd(k); return e ? atoi(e->v) : d; }
void hal_kv_set_i32(const char *k, int32_t v) { char b[16]; snprintf(b, 16, "%d", (int)v); hal_kv_set_str(k, b); }
void hal_kv_erase_all(void) { NE = 0; }
void hal_kv_set_str_nc(const char *k, const char *v) { hal_kv_set_str(k, v); }
void hal_kv_set_i32_nc(const char *k, int32_t v) { hal_kv_set_i32(k, v); }
void hal_kv_erase(const char *k) { for (int i = 0; i < NE; i++) if (!strcmp(E[i].k, k)) { E[i] = E[--NE]; return; } }
void hal_kv_commit(void) {}
uint32_t hal_kv_failures(void) {return 0;}
uint32_t hal_rand(void) { return (uint32_t)rand(); }

int sim_brightness = 80;
void hal_backlight_set(int p) { sim_brightness = p; }
void hal_volume_set(int p) { (void)p; }
int sim_beeps;   /* r4.0：提示音次数（/__sim/state 暴露 beeps，验证 sched.remindWay） */
void hal_beep(void) { sim_beeps++; }

/* 固定时间：2026-12-06 14:36（与原型截图一致） */
int sim_hour = 14, sim_min = 36;
/* Optional deterministic wall clock for reboot/RTC tests; other simulator
   scripts keep the original frozen clock. */
static int s_life_source = -1;
static int64_t s_life_epoch;
static uint32_t s_life_tick;
void sim_life_clock(int source, int64_t epoch)
{
    s_life_source = source; s_life_epoch = epoch; s_life_tick = lv_tick_get();
}
static int64_t sim_life_now(void) { return s_life_epoch + (lv_tick_get() - s_life_tick) / 1000; }
void hal_time_now(struct tm *o)
{
    if (s_life_source >= 0) { time_t t = (time_t)sim_life_now(); gmtime_r(&t, o); return; }
    memset(o, 0, sizeof *o);
    o->tm_year = 126; o->tm_mon = 11; o->tm_mday = 6; o->tm_hour = sim_hour; o->tm_min = sim_min; o->tm_wday = 0; o->tm_isdst = 0;
    struct tm c = *o; mktime(&c); o->tm_yday = c.tm_yday; o->tm_wday = c.tm_wday;   /* r3.2：补全 yday/wday（相对时间「昨天」依赖） */
}
bool sim_ntp_on = true; int sim_ntp_starts;   /* r4.0 clock.ntp：模拟 SNTP 开关（/__sim/state 暴露 ntp、ntpStarts） */
void hal_time_ntp_enable(bool on) { if (on == sim_ntp_on) return; sim_ntp_on = on; if (on) sim_ntp_starts++; }
bool hal_time_ntp_enabled(void) { return sim_ntp_on; }
bool hal_time_synced(void) { return sim_ntp_on; }

bool hal_time_set_unix(int64_t t) { (void)t; return true; }
int hal_mic_state(void) { return HAL_MIC_OK; }
int hal_time_source(void) { return s_life_source >= 0 ? s_life_source : sim_ntp_on ? 2 : 1; }
void hal_time_set_tz(int m) { (void)m; }
bool hal_rtc_read(struct tm *o) { hal_time_now(o); return true; }
/* r4.1：kapi 的闹钟 / 任务时限按 Unix 秒算，必须与模拟时钟（sim_hour:sim_min）一致：模拟时钟被拨动时重新对齐，之后按真实秒数流逝 */
int64_t sim_skip_s;   /* r4.3：脚本 skip 快进的秒数（情绪衰减等按 Unix 秒计时的逻辑跟着快进） */
int64_t hal_unix_now(void)
{
    if (s_life_source >= 0) return sim_life_now();
    static int lh = -1, lm = -1; static time_t set_real;
    if (sim_hour != lh || sim_min != lm) { lh = sim_hour; lm = sim_min; set_real = time(NULL); }
    struct tm t; hal_time_now(&t); t.tm_isdst = -1;
    return (int64_t)mktime(&t) + (int64_t)(time(NULL) - set_real) + sim_skip_s;
}
bool hal_env_poll(void)
{
    static uint32_t last;
    static bool started;
    uint32_t now = lv_tick_get();
    if (started && now - last < 30000) return false;
    started = true; last = now;
    return true;
}
bool hal_env_read(float *t, float *h) { if (getenv("KOBI_SIM_NOENV")) return false; *t = 22.4f; *h = 46; return true; }   /* r4.2：KOBI_SIM_NOENV=1 模拟没有温湿度传感器 */
bool hal_imu_read(float *x, float *y, float *z) { *x = 0; *y = 0; *z = 1; return true; }
static bool maze_sim_active, maze_sim_frozen;
static hal_imu_state_t maze_sim_state = HAL_IMU_READY;
static float maze_sim_x, maze_sim_y, maze_sim_z = 1;
static uint32_t maze_sim_seq, maze_sim_at;
void sim_maze_imu(hal_imu_state_t state, float x, float y, float z) {
    maze_sim_state = state; maze_sim_x = x; maze_sim_y = y; maze_sim_z = z;
    maze_sim_frozen = false;
}
void sim_maze_imu_freeze(void) { maze_sim_frozen = true; }
void hal_imu_stream_set(bool active) { maze_sim_active = active; }
hal_imu_state_t hal_imu_stream_latest(float *x, float *y, float *z, uint32_t *seq) {
    if (!maze_sim_active) return HAL_IMU_STARTING;
    if (maze_sim_state != HAL_IMU_READY) return maze_sim_state;
    uint32_t now = lv_tick_get();
    if (!maze_sim_frozen && now - maze_sim_at >= 24) { ++maze_sim_seq; maze_sim_at = now; }
    *x = maze_sim_x; *y = maze_sim_y; *z = maze_sim_z; *seq = maze_sim_seq;
    return HAL_IMU_READY;
}

bool hal_battery_voltage(float *v) { *v = 3.98f; return true; }

/* ---------- Wi-Fi / BLE：模拟器样本 ---------- */
static bool s_w = true, s_b = true;
void hal_wifi_enable(bool on) { s_w = on; }
bool hal_wifi_enabled(void) { return s_w; }
hal_wifi_state_t hal_wifi_state(char *s, size_t c) { if (s) snprintf(s, c, "Kobi-Home"); return s_w ? HAL_WIFI_CONNECTED : HAL_WIFI_OFF; }
void hal_wifi_scan_async(hal_scan_cb_t cb, void *ud)
{
    static const hal_ap_t aps[] = {{"Kobi-Home", -42, true, true}, {"CMCC-5G-A3F1", -58, true, true}, {"TP-LINK_2.4G", -66, true, false}, {"Guest", -71, false, false}};
    cb(aps, 4, ud);
}
void hal_wifi_connect_async(const char *s, const char *p, hal_result_cb_t cb, void *ud) { (void)s; (void)p; if (cb) cb(true, "", ud); }
void hal_wifi_forget(const char *s) { (void)s; }
int hal_wifi_saved(char (*ss)[33], int max) { if (max > 0) snprintf(ss[0], 33, "Kobi-Home"); return max > 0 ? 1 : 0; }
void hal_ble_enable(bool on) { s_b = on; }
bool hal_ble_enabled(void) { return s_b; }
void hal_ble_scan_async(int sec, hal_ble_cb_t cb, void *ud)
{
    (void)sec;
    static const hal_ble_dev_t d[] = {{"Kobi Buds", "A4:C1:38:11:22:33", -48, 0}, {"书房音箱", "D2:11:5E:60:7A:10", -55, 0}, {"Mi Band 8", "C8:0F:10:AA:BB:01", -63, 1}, {"Zion 的手机", "5F:21:9A:0C:44:E2", -70, 1}};
    cb(d, 4, true, ud);
}

static hal_result_cb_t s_pcb; static void *s_pud;
void hal_ble_pair_async(const char *addr, uint8_t t, hal_passkey_cb_t pk, hal_result_cb_t cb, void *ud) { (void)addr; (void)t; s_pcb = cb; s_pud = ud; if (pk) pk(123456, ud); else hal_ble_passkey_reply(true); }
void hal_ble_passkey_reply(bool accept) { if (s_pcb) { hal_result_cb_t c = s_pcb; s_pcb = NULL; c(accept, accept ? "" : "已取消配对", s_pud); } }
void hal_ble_unpair(const char *addr, uint8_t t) { (void)addr; (void)t; }
int hal_ble_bonded(char (*a)[18], int max) { (void)a; (void)max; return -1; }
/* ---------- HTTP：模拟器从本地 fixture 读 ---------- */
static char *slurp(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = malloc(l + 1); fread(b, 1, l, f); b[l] = 0; fclose(f); if (n) *n = l; return b;
}
void hal_http_get_auth_async(const char *url, const char *bearer, hal_http_cb_t cb, void *ud)
{
    /* 模拟器没有网络：/models 返回固定列表（仅用于界面截图与流程测试） */
    (void)bearer;
    if (strstr(url, "/models")) { const char *b = "{\"data\":[{\"id\":\"gpt-4o-mini\"},{\"id\":\"gpt-4o\"}]}"; cb(200, b, strlen(b), ud); return; }
    cb(-1, NULL, 0, ud);
}
void hal_http_get_async(const char *url, hal_http_cb_t cb, void *ud)
{
    size_t n = 0; char *b = NULL;
    if (strstr(url, "geocoding")) b = slurp("tests/data/geocode_shanghai.json", &n);
    else b = slurp("sim/fixtures/wx_proto_shanghai.json", &n);   /* r3.2：与原型同一份模拟数据（sim/gen_wx_fixture.js 由原型 weatherFor 生成） */
    cb(b ? 200 : -1, b, n, ud);
    free(b);
}

/* ---------- AI：模拟器不联网，回放一段固定流 ---------- */
uint32_t hal_ai_chat_async(const hal_ai_cfg_t *c, const char *m, int mt, hal_chat_cb_t cb, void *ud)
{
    (void)c; (void)m; (void)mt;
    cb("[emo:happy]", false, 0, ud);
    cb("今天上海阴转小雨，最高 17°，出门记得带伞哦。", false, 0, ud);
    cb(NULL, true, 0, ud);
    return 1;
}
/* r4.2：经供应商层的 LLM 请求（模拟器不联网）：
 *  - 带工具且最后一条是用户说「亮度 N」→ 回放一个 OpenAI 流式工具调用 set_brightness{level:N}（经 kprov 的真实流解析器）；
 *  - 最后一条是工具结果 → 「好的，亮度调到 N 了。」；
 *  - 其它 → 与 hal_ai_chat_async 相同的固定回答。sim_llm_rounds 记录调用次数（/__sim/state 可读）。 */
int sim_llm_rounds, sim_llm_last_tools;
static const char *last_role_content(cJSON *a, const char **role)
{
    cJSON *m = cJSON_GetArrayItem(a, cJSON_GetArraySize(a) - 1);
    *role = cJSON_GetStringValue(cJSON_GetObjectItem(m, "role"));
    return cJSON_GetStringValue(cJSON_GetObjectItem(m, "content"));
}
uint32_t hal_llm_async(const ai_prov_t *p, const char *msgs, const char *tools, int mt, bool low, hal_chat_cb_t cb, hal_tools_cb_t tcb, void *ud)
{
    (void)p; (void)mt; (void)low;
    static uint32_t seq; seq++;
    sim_llm_rounds++; sim_llm_last_tools = tools && strstr(tools, "set_brightness") ? 1 : 0;
    cJSON *a = cJSON_Parse(msgs); const char *role = NULL; const char *c = last_role_content(a, &role);
    kp_stream_t *ks = (kp_stream_t *)calloc(1, sizeof *ks);
    kp_stream_init(ks, KPA_OPENAI, NULL, NULL, NULL);
    char sse[600];
    /* Test-only scripted model, drives the real on-screen typed tool loop. */
    const char *scenario = NULL;
    cJSON *m; int receipts = 0;
    cJSON_ArrayForEach(m, a) {
        const char *r = cJSON_GetStringValue(cJSON_GetObjectItem(m, "role"));
        const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(m, "content"));
        if (r && !strcmp(r, "tool")) receipts++;
        if (r && !strcmp(r, "user") && v && !strncmp(v, "tooltest:", 9)) scenario = v + 9;
    }
    if (scenario) {
        bool success = !strcmp(scenario, "normal") && receipts > 0;
        bool error = !strcmp(scenario, "disconnect") && receipts > 0;
        bool repeat = !strcmp(scenario, "repeat");
        bool awaiting = !strcmp(scenario, "await");
        bool fail = !strcmp(scenario, "failure");
        if (!success && !error) {
            char args[48];
            if (awaiting) snprintf(args, sizeof args, "{\\\"on\\\":false}");
            else snprintf(args, sizeof args, "{\\\"level\\\":%d}", fail ? 1000 : repeat ? 42 : receipts == 3 ? 90 : 40 + receipts);
            snprintf(sse, sizeof sse,
                "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_sim%d\",\"type\":\"function\",\"function\":{\"name\":\"%s\",\"arguments\":\"%s\"}}]}}]}\n\n"
                "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\ndata: [DONE]\n\n",
                receipts, awaiting ? "set_wifi" : "set_brightness", args);
            kp_stream_feed(ks, sse, strlen(sse)); kp_stream_end(ks);
        }
        cJSON_Delete(a);
        if (!receipts && !success) cb("我先看看。", false, 0, ud);
        if (success) cb("亮度已调整。", false, 0, ud);
        if (tcb && !error) tcb(ks, 200, NULL, ud); else { kp_stream_free(ks); free(ks); }
        cb(NULL, true, error ? AE_CUT : 0, ud);
        return seq;
    }
    if (tools && role && !strcmp(role, "user") && c && strstr(c, "亮度")) {
        int lv = 50; for (const char *q = c; *q; q++) if (*q >= '0' && *q <= '9') { lv = atoi(q); break; }
        snprintf(sse, sizeof sse,
            "data: {\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\",\"content\":null,\"tool_calls\":[{\"index\":0,\"id\":\"call_sim1\",\"type\":\"function\",\"function\":{\"name\":\"set_brightness\",\"arguments\":\"{\\\"level\\\":\"}}]}}]}\n\n"
            "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\" %d}\"}}]}}]}\n\n"
            "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\ndata: [DONE]\n\n", lv);
        kp_stream_feed(ks, sse, strlen(sse)); kp_stream_end(ks);
        cJSON_Delete(a);
        if (tcb) tcb(ks, 200, NULL, ud); else { kp_stream_free(ks); free(ks); }
        cb(NULL, true, 0, ud);
        return seq;
    }
    if (role && !strcmp(role, "tool")) {
        cJSON *r = cJSON_Parse(c ? c : "{}"); cJSON *b = cJSON_GetObjectItem(r, "brightness");
        char t[80]; snprintf(t, sizeof t, "好的，亮度调到 %d 了。", cJSON_IsNumber(b) ? b->valueint : -1); cJSON_Delete(r);
        cJSON_Delete(a); kp_stream_free(ks); free(ks);
        cb("[emo:happy]", false, 0, ud); cb(t, false, 0, ud);
        if (tcb) { kp_stream_t *e = (kp_stream_t *)calloc(1, sizeof *e); kp_stream_init(e, KPA_OPENAI, NULL, NULL, NULL); tcb(e, 200, NULL, ud); }
        cb(NULL, true, 0, ud);
        return seq;
    }
    cJSON_Delete(a); kp_stream_free(ks); free(ks);
    cb("[emo:happy]", false, 0, ud);
    cb("今天上海阴转小雨，最高 17°，出门记得带伞哦。", false, 0, ud);
    if (tcb) { kp_stream_t *e = (kp_stream_t *)calloc(1, sizeof *e); kp_stream_init(e, KPA_OPENAI, NULL, NULL, NULL); tcb(e, 200, NULL, ud); }
    cb(NULL, true, 0, ud);
    return seq;
}
void hal_ai_cancel(uint32_t h) { (void)h; }
/* r4.2：模拟器不联网：通用请求一律返回 200 + 按 URL 给的固定响应（ASR 文本 / TTS 少量 PCM / 火山成功码） */
int sim_req_count;
void hal_http_req_async(const kp_req_t *r, size_t cap, const char *want, hal_req_cb_t cb, void *ud)
{
    (void)cap; sim_req_count++;
    if (strstr(r->url, "/audio/transcriptions")) { const char *b = "{\"text\":\"\"}"; cb(200, b, strlen(b), NULL, ud); return; }
    if (strstr(r->url, "/recognize/flash")) { const char *b = "{\"result\":{\"text\":\"\"}}"; cb(200, b, strlen(b), want ? "20000003" : NULL, ud); return; }
    if (strstr(r->url, "/api/v1/tts")) { const char *b = "{\"code\":3000,\"data\":\"AAAAAAAA\"}"; cb(200, b, strlen(b), NULL, ud); return; }
    static const char pcm[64]; cb(200, pcm, sizeof pcm, NULL, ud);
}
bool hal_rec_start(void) { return true; }
void hal_rec_stop(void) {}
void hal_rec_cancel(void) {}
float hal_rec_level(void) { return .5f; }
void hal_stt_async(const hal_ai_cfg_t *c, const char *lang, hal_text_cb_t cb, void *ud) { (void)c; (void)lang; cb("今天天气怎么样", NULL, ud); }
bool hal_rec_limit_hit(void) { return false; }
float hal_rec_peak(void) { return .3f; }
bool hal_rec_save_wav(const char *path, int *ms) { FILE *f = fopen(path, "wb"); if (!f) return false; char h[44] = {0}; fwrite(h, 1, 44, f); fclose(f); if (ms) *ms = 2300; return true; }
void hal_play_wav_async(const char *p, hal_result_cb_t cb, void *ud) { (void)p; if (cb) cb(true, "", ud); }
void hal_stt_file_async(const hal_ai_cfg_t *c, const char *p, const char *l, hal_text_cb_t cb, void *ud) { (void)c; (void)p; (void)l; cb("明早九点交周报", NULL, ud); }
float sim_tts_last_speed = 0;   /* r4.0：最近一次 OpenAI 兼容 TTS 请求的语速（/__sim/state 暴露） */
void hal_tts_async(const hal_ai_cfg_t *c, const char *v, const char *t, float speed, hal_result_cb_t cb, void *ud) { (void)c; (void)v; (void)t; sim_tts_last_speed = speed; if (cb) cb(true, "", ud); }
void hal_tts_stop(void) {}
bool hal_tts_playing(void) { return false; }

/* r4.2：模拟器把资源包文件读进内存（与设备同一套 kres 装载代码）。KOBI_RES 环境变量可改路径；不存在 = 模拟缺资源 */
void hal_res_map(const uint8_t **base, size_t *len)
{
    *base = NULL; *len = 0;
    const char *p = getenv("KOBI_RES"); if (!p) p = "build-sim/kobi-res.bin";
    size_t n = 0; char *b = slurp(p, &n);
    if (b) { *base = (const uint8_t *)b; *len = n; }
}
uint32_t hal_cpu_mhz(void) { return 240; }
void hal_perf_line(const char *s) { printf("[perf] %s\n", s); }
uint32_t hal_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000000ull + t.tv_nsec / 1000); }
void hal_part_info(hal_partinfo_t *o)
{
    memset(o, 0, sizeof *o);
    snprintf(o->running, sizeof o->running, "ota_0"); snprintf(o->next, sizeof o->next, "ota_1"); snprintf(o->state, sizeof o->state, "valid");
    o->run_addr = 0x20000; o->run_size = 0x520000; o->res_addr = 0xA60000; o->res_size = 0x5A0000;
}
void hal_storage_info(hal_storage_t *o)
{
    memset(o, 0, sizeof *o);
    o->flash_total = 32u * 1024 * 1024; o->app_size = 3900000; o->app_part = 7u * 1024 * 1024;
    o->data_total = 8u * 1024 * 1024 - 2 * 4096 * 4; o->data_used = 48 * 1024;
    o->sd_present = true; o->sd_total = 29ull * 1024 * 1024 * 1024; o->sd_free = 27ull * 1024 * 1024 * 1024;
}
void hal_device_info(hal_devinfo_t *o)
{
    snprintf(o->chip, sizeof o->chip, "ESP32-C5 v1.2");
    snprintf(o->idf, sizeof o->idf, "v5.5.4");
    snprintf(o->mac, sizeof o->mac, "D0:CF:26:12:09:37");   /* r3.2 公平对照：模拟 MAC，序列号与原型示例 KBC5-2612-0937 一致 */
    o->psram_total = 8u * 1024 * 1024; o->psram_free = 7300000; o->sram_free = 180000;
}
void hal_restart(void) {}
const char *hal_sd_dir(void) { mkdir("build-sim/sd", 0755); return "build-sim/sd"; }
void hal_sd_release(void) {}
bool hal_data_readonly(void) { return false; }
bool hal_data_format(void) { return true; }
bool hal_factory_reset(void) { return true; }
void hal_boot_info(hal_bootinfo_t *o) { memset(o, 0, sizeof *o); o->last_stage = 12; o->reset_reason = 1; o->heap_min_int = 120000; o->heap_min_psram = 6900000; o->largest_int = 90000; }
const char *hal_reset_reason_text(int r) { (void)r; return "上电"; }
bool hal_coredump_export(const char *p) { (void)p; return false; }
bool hal_coredump_raw(uint8_t **b, size_t *n) { *b = NULL; *n = 0; return false; }
void hal_coredump_erase(void) { }
#include "cJSON.h"
void hal_coredump_info(void *o) { cJSON_AddBoolToObject((cJSON *)o, "present", false); cJSON_AddStringToObject((cJSON *)o, "state", "none"); }
bool hal_wifi_sta_pass(char *out, size_t cap) { if (cap) out[0] = 0; return false; }
/* r4.2：模拟器不联网。更新源是默认占位（私有仓库）时如实报不可读；其它地址报已是最新 */
void hal_ota_check_async(const char *u, hal_ota_cb_t cb, void *ud)
{
    if (!u || strncmp(u, "https://", 8)) { cb(-1, 0, "更新地址必须是 https://", ud); return; }
    if (strstr(u, "github.com/king0929zion/kobi-fw/")) { cb(-1, 0, "更新源不可读（HTTP 404）：私有仓库设备无法匿名读取", ud); return; }
    cb(0, 0, "已是最新版本", ud);
}
int hal_ota_checked(char *ver, size_t vn, uint32_t *size, int *key) { (void)ver; (void)vn; (void)size; (void)key; return 0; }
const char *hal_ptab_id(void) { return "kobi-pt-r431"; }
void hal_ota_install_async(hal_ota_cb_t cb, void *ud) { cb(-1, 0, "模拟器不支持", ud); }
void hal_ota_invalidate(void) {}
uint32_t hal_ota_ticket(void) {return 0;}
int hal_ota_state(void) {return 0;}
bool hal_ota_mark_valid(void) {return true;}
bool hal_ota_pending_verify(void) { return false; }
static bool s_web;
bool hal_web_start(bool ap, int m, const char *c, hal_web_req_t h) { (void)ap; (void)m; (void)c; (void)h; s_web = true; return true; }
void hal_web_stop(void) { s_web = false; }
bool hal_web_running(char *a, size_t c) { if (a) snprintf(a, c, "192.168.4.1"); return s_web; }
void hal_heap_info(uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) { if (a) *a = 150000; if (b) *b = 120000; if (c) *c = 7000000; if (d) *d = 6900000; }
/* r4：语音线程（模拟器 + mock 联调时是真线程）投递到 UI 线程：加锁队列，sim 主循环每步排空（lv_async_call 不是线程安全的） */
typedef struct { void (*fn)(void *); void *arg; } uip_t;
static uip_t s_uiq[256]; static int s_uiq_n; static pthread_mutex_t s_uiq_mx = PTHREAD_MUTEX_INITIALIZER;
bool hal_ui_post(void (*fn)(void *), void *arg)
{
    bool ok = false;
    pthread_mutex_lock(&s_uiq_mx);
    if (s_uiq_n < 256) { s_uiq[s_uiq_n].fn = fn; s_uiq[s_uiq_n].arg = arg; s_uiq_n++; ok = true; }
    pthread_mutex_unlock(&s_uiq_mx);
    return ok;   /* r4.1：队列满 = 投递失败，调用方回收 */
}
bool hal_ui_post_chat_ordered(void (*fn)(void *), void *arg) { return hal_ui_post(fn, arg); }
void sim_ui_drain(void)
{
    uip_t q[256]; int n;
    pthread_mutex_lock(&s_uiq_mx); n = s_uiq_n; memcpy(q, s_uiq, sizeof(uip_t) * (size_t)n); s_uiq_n = 0; pthread_mutex_unlock(&s_uiq_mx);
    for (int i = 0; i < n; i++) q[i].fn(q[i].arg);
}
/* r4.0 设备管理协议：模拟器版本 */
bool sim_http_on;
bool hal_api_running(void) { return sim_http_on; }
bool sim_mdns_paired;   /* r4.0：模拟 mDNS TXT paired（/__sim/state 暴露 mdnsPaired） */
void hal_mdns_set_paired(bool paired) { sim_mdns_paired = paired; }
bool sim_mdns_pw; bool sim_rng_bad;   /* r4.1：模拟 TXT pw 与「随机源不可用」 */
void hal_mdns_set_pair_window(bool open) { sim_mdns_pw = open; }
bool hal_rng_ok(void) { return !sim_rng_bad; }
void hal_health_get(hal_health_t *h) { memset(h, 0, sizeof *h); snprintf(h->ota, sizeof h->ota, "%s", "confirmed"); }
void hal_ui_heartbeat(void) {}
const char *hal_softap_pass(void) { return s_web ? "12345678" : ""; }
void hal_ip_str(char *out, size_t cap) { snprintf(out, cap, "127.0.0.1"); }
int hal_wifi_rssi(void) { return -45; }
const char *hal_ota_push_begin(const char *b, const char *v, uint32_t s, const char *h, const char *g) { (void)b; (void)v; (void)s; (void)h; (void)g; return "模拟器不支持 OTA"; }
const char *hal_ota_push_write(const void *d, size_t n) { (void)d; (void)n; return "模拟器不支持 OTA"; }
const char *hal_ota_push_commit(void) { return "模拟器不支持 OTA"; }
void hal_ota_push_abort(void) {}
bool hal_weather_run(void (*work)(void *),void *arg) { work(arg); return true; }
char *hal_http_get_sync(const char *url, int *st)
{
    size_t n=0;
    char *b = strstr(url,"/forecast?") && !getenv("KOBI_WX_OFFLINE") ? slurp("sim/fixtures/wx_proto_shanghai.json",&n) : NULL;
    *st = b ? 200 : -1;
    return b;
}
/* r4.3.2：模拟器城市搜索 = 同一份 wx_geo_search，HTTP 换成固定样本 */
static char *sim_geo_get(const char *url, int *st, void *ud) { (void)ud; size_t n = 0; char *b = strstr(url, "geocoding") ? slurp("tests/data/geocode_shanghai.json", &n) : NULL; *st = b ? 200 : -1; return b; }
void hal_geo_search_async(const char *q, hal_geo_cb_t cb, void *ud) { wx_place_t r[8]; int n = wx_city_local(q,r,8); if (!n) n = wx_geo_search(q, sim_geo_get, NULL, r, 8); cb(n, r, ud); }
int hal_geo_search_sync(const char *q, wx_place_t *out, int max, int timeout_ms) { (void)timeout_ms; return wx_city_local(q,out,max); }
const char *hal_data_dir(void) { const char *d = getenv("KOBI_SIM_DATA"); if (!d || !*d) d = "build-sim/data"; mkdir(d, 0755); return d; }   /* r4.0：联调模式可用独立数据目录 */
