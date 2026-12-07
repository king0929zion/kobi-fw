/* 模拟器平台层：只用于主机截图自查。数据为模拟器固定样本（不进入固件）。 */
#include "kobi_hal.h"
#include "kobi_core.h"
#include "lvgl.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* ---------- KV（内存） ---------- */
typedef struct { char k[32]; char v[256]; } ent_t;
static ent_t E[96]; static int NE;
static ent_t *fnd(const char *k) { for (int i = 0; i < NE; i++) if (!strcmp(E[i].k, k)) return &E[i]; return NULL; }
bool hal_kv_get_str(const char *k, char *o, size_t c) { ent_t *e = fnd(k); if (!e) return false; snprintf(o, c, "%s", e->v); return true; }
void hal_kv_set_str(const char *k, const char *v) { ent_t *e = fnd(k); if (!e && NE < 96) { e = &E[NE++]; snprintf(e->k, 32, "%s", k); } if (e) snprintf(e->v, 256, "%s", v); }
int32_t hal_kv_get_i32(const char *k, int32_t d) { ent_t *e = fnd(k); return e ? atoi(e->v) : d; }
void hal_kv_set_i32(const char *k, int32_t v) { char b[16]; snprintf(b, 16, "%d", (int)v); hal_kv_set_str(k, b); }
void hal_kv_erase_all(void) { NE = 0; }

int sim_brightness = 80;
void hal_backlight_set(int p) { sim_brightness = p; }
void hal_volume_set(int p) { (void)p; }
void hal_beep(void) {}

/* 固定时间：2026-12-06 14:36（与原型截图一致） */
int sim_hour = 14, sim_min = 36;
void hal_time_now(struct tm *o)
{
    memset(o, 0, sizeof *o);
    o->tm_year = 126; o->tm_mon = 11; o->tm_mday = 6; o->tm_hour = sim_hour; o->tm_min = sim_min; o->tm_wday = 0; o->tm_isdst = 0;
}
bool hal_time_synced(void) { return true; }
bool hal_env_read(float *t, float *h) { *t = 22.4f; *h = 46; return true; }
bool hal_imu_read(float *x, float *y, float *z) { *x = 0; *y = 0; *z = 1; return true; }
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
    else b = slurp("tests/data/forecast_fixture.json", &n);
    cb(b ? 200 : -1, b, n, ud);
    free(b);
}

/* ---------- AI：模拟器不联网，回放一段固定流 ---------- */
int hal_ai_chat_async(const hal_ai_cfg_t *c, const char *m, hal_chat_cb_t cb, void *ud)
{
    (void)c; (void)m;
    cb("[emo:happy]", false, NULL, ud);
    cb("今天上海阴转小雨，最高 17°，出门记得带伞哦。", false, NULL, ud);
    cb(NULL, true, NULL, ud);
    return 0;
}
void hal_ai_cancel(int h) { (void)h; }
bool hal_rec_start(void) { return true; }
void hal_rec_stop(void) {}
void hal_rec_cancel(void) {}
float hal_rec_level(void) { return .5f; }
void hal_stt_async(const hal_ai_cfg_t *c, hal_text_cb_t cb, void *ud) { (void)c; cb("今天天气怎么样", NULL, ud); }
void hal_tts_async(const hal_ai_cfg_t *c, const char *v, const char *t, hal_result_cb_t cb, void *ud) { (void)c; (void)v; (void)t; if (cb) cb(true, "", ud); }
void hal_tts_stop(void) {}
bool hal_tts_playing(void) { return false; }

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
    snprintf(o->mac, sizeof o->mac, "模拟器");
    o->psram_total = 8u * 1024 * 1024; o->psram_free = 7300000; o->sram_free = 180000;
}
void hal_restart(void) {}
void hal_ui_post(void (*fn)(void *), void *arg) { lv_async_call(fn, arg); }
#include <sys/stat.h>
const char *hal_data_dir(void) { mkdir("build-sim/data", 0755); return "build-sim/data"; }
