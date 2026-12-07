/* Kobi OS 平台层（真机）：NVS、背光、音频、SNTP+RTC、传感器、Wi-Fi、BLE、HTTPS、OpenAI 兼容 AI、存储 */
#include "kobi_hal.h"
#include "kobi_core.h"
#include "bsp/esp-bsp.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_mac.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_partition.h"
#include "esp_ota_ops.h"
#include "esp_image_format.h"
#include "esp_idf_version.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_vfs_fat.h"
#include "wear_levelling.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_codec_dev.h"
#include "lvgl.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "esp_random.h"
void ble_store_config_init(void);
#include "services/gap/ble_svc_gap.h"

static const char *TAG = "hal";

/* ================= UI 线程投递 ================= */
typedef struct { void (*fn)(void *); void *arg; } post_t;
static void post_tramp(void *p) { post_t *x = (post_t *)p; x->fn(x->arg); free(x); }
void hal_ui_post(void (*fn)(void *), void *arg)
{
    post_t *x = (post_t *)malloc(sizeof(post_t));
    x->fn = fn; x->arg = arg;
    if (bsp_display_lock(UINT32_MAX)) { lv_async_call(post_tramp, x); bsp_display_unlock(); }
    else free(x);
}

/* ================= 设置存储（NVS） ================= */
static nvs_handle_t s_nvs;
static bool nvs_ok(void) { if (!s_nvs) return nvs_open("kobi", NVS_READWRITE, &s_nvs) == ESP_OK; return true; }
bool hal_kv_get_str(const char *key, char *out, size_t cap) { size_t n = cap; return nvs_ok() && nvs_get_str(s_nvs, key, out, &n) == ESP_OK; }
void hal_kv_set_str(const char *key, const char *val) { if (nvs_ok()) { nvs_set_str(s_nvs, key, val); nvs_commit(s_nvs); } }
int32_t hal_kv_get_i32(const char *key, int32_t def) { int32_t v = def; if (nvs_ok()) nvs_get_i32(s_nvs, key, &v); return v; }
void hal_kv_set_i32(const char *key, int32_t v) { if (nvs_ok()) { nvs_set_i32(s_nvs, key, v); nvs_commit(s_nvs); } }
void hal_kv_erase_all(void) { if (nvs_ok()) { nvs_erase_all(s_nvs); nvs_commit(s_nvs); } }

/* ================= 显示 / 声音 ================= */
void hal_backlight_set(int p) { bsp_display_brightness_set(p < 0 ? 0 : p > 100 ? 100 : p); }

#define SR 24000
static esp_codec_dev_handle_t s_codec;
static SemaphoreHandle_t s_audio_mx;
static int s_vol = 60;
static bool s_codec_open;
static bool audio_open(void)
{
    if (!s_codec) s_codec = bsp_audio_codec_speaker_init();
    if (!s_codec) return false;
    if (s_codec_open) return true;
    esp_codec_dev_sample_info_t fs = {.bits_per_sample = 16, .channel = 1, .sample_rate = SR};
    if (esp_codec_dev_open(s_codec, &fs) != ESP_CODEC_DEV_OK) return false;
    esp_codec_dev_set_in_gain(s_codec, 30.0f);
    esp_codec_dev_set_out_vol(s_codec, s_vol);
    s_codec_open = true;
    return true;
}
void hal_volume_set(int p) { s_vol = p; if (s_codec && s_codec_open) esp_codec_dev_set_out_vol(s_codec, p); }
static void play_pcm(const int16_t *pcm, size_t samples)
{
    esp_codec_dev_write(s_codec, (void *)pcm, samples * 2);
}
static void beep_task(void *arg)
{
    (void)arg;
    if (xSemaphoreTake(s_audio_mx, pdMS_TO_TICKS(50)) == pdTRUE) {
        if (audio_open()) {
            bsp_board_pa_set(true);
            const int n = SR * 45 / 100;
            int16_t *b = (int16_t *)heap_caps_malloc(n * 2, MALLOC_CAP_SPIRAM);
            if (b) {
                for (int i = 0; i < n; i++) {
                    float t = (float)i / SR, v = 0;
                    const float fr[2] = {880.f, 1318.5f}, d[2] = {0, .13f};
                    for (int k = 0; k < 2; k++) { float u = t - d[k]; if (u >= 0 && u < .32f) { float env = u < .015f ? u / .015f : expf(-(u - .015f) * 28); v += sinf(6.2832f * fr[k] * u) * env; } }
                    b[i] = (int16_t)(v * 6000);
                }
                play_pcm(b, n);
                free(b);
            }
            vTaskDelay(pdMS_TO_TICKS(60));
            bsp_board_pa_set(false);
        }
        xSemaphoreGive(s_audio_mx);
    }
    vTaskDelete(NULL);
}
void hal_beep(void) { xTaskCreate(beep_task, "beep", 4096, NULL, 4, NULL); }

/* ================= 时间：SNTP 校时写入 PCF85063，断网用 RTC ================= */
static bool s_synced;
static void sntp_cb(struct timeval *tv)
{
    (void)tv;
    s_synced = true;
    time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
    bsp_sensor_datetime_t d = {(uint16_t)(tm.tm_year + 1900), (uint8_t)(tm.tm_mon + 1), (uint8_t)tm.tm_mday, (uint8_t)tm.tm_hour, (uint8_t)tm.tm_min, (uint8_t)tm.tm_sec, (uint8_t)tm.tm_wday};
    bsp_rtc_set_datetime(&d);
    ESP_LOGI(TAG, "SNTP 校时完成并写入 RTC");
}
static void time_init(void)
{
    setenv("TZ", "CST-8", 1); tzset();      /* 默认 Asia/Shanghai */
    bsp_sensor_datetime_t d;
    if (bsp_rtc_get_datetime(&d) == ESP_OK) {
        struct tm tm = {.tm_year = d.year - 1900, .tm_mon = d.month - 1, .tm_mday = d.day, .tm_hour = d.hour, .tm_min = d.minute, .tm_sec = d.second};
        time_t t = mktime(&tm); struct timeval tv = {t, 0}; settimeofday(&tv, NULL);
    }
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "ntp.aliyun.com");
    esp_sntp_setservername(1, "pool.ntp.org");
    sntp_set_time_sync_notification_cb(sntp_cb);
    esp_sntp_init();
}
void hal_time_now(struct tm *out) { time_t t = time(NULL); localtime_r(&t, out); }
bool hal_time_synced(void) { return s_synced; }

/* ================= 传感器 ================= */
bool hal_env_read(float *t, float *h) { return bsp_environment_get_data(t, h) == ESP_OK; }
bool hal_imu_read(float *ax, float *ay, float *az)
{
    bsp_imu_data_t d;
    if (bsp_imu_get_data(&d) != ESP_OK) return false;
    *ax = d.accel_x; *ay = d.accel_y; *az = d.accel_z; return true;
}
bool hal_battery_voltage(float *v) { uint16_t raw; return bsp_battery_get_voltage(v, &raw) == ESP_OK; }

/* ================= Wi-Fi ================= */
static bool s_wifi_on = true, s_wifi_started;
static volatile hal_wifi_state_t s_wst = HAL_WIFI_IDLE;
static char s_wssid[33];
static EventGroupHandle_t s_wev;
#define EV_IP BIT0
#define EV_FAIL BIT1
static void wifi_ev(void *a, esp_event_base_t base, int32_t id, void *data)
{
    (void)a;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_wst == HAL_WIFI_CONNECTING) xEventGroupSetBits(s_wev, EV_FAIL);
        else if (s_wst == HAL_WIFI_CONNECTED) { s_wst = HAL_WIFI_IDLE; if (s_wifi_on) esp_wifi_connect(); }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_wst = HAL_WIFI_CONNECTED;
        wifi_config_t c; if (esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK) snprintf(s_wssid, sizeof s_wssid, "%s", (char *)c.sta.ssid);
        xEventGroupSetBits(s_wev, EV_IP);
    }
}
static void wifi_start(void)
{
    if (s_wifi_started) return;
    if (bsp_wifi_start() == ESP_OK) {
        s_wifi_started = true;
        wifi_config_t c;
        if (esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK && c.sta.ssid[0]) { s_wst = HAL_WIFI_CONNECTING; snprintf(s_wssid, sizeof s_wssid, "%s", (char *)c.sta.ssid); esp_wifi_connect(); s_wst = HAL_WIFI_IDLE; }
    }
}
void hal_wifi_enable(bool on)
{
    s_wifi_on = on;
    if (on) { wifi_start(); }
    else if (s_wifi_started) { esp_wifi_disconnect(); esp_wifi_stop(); s_wifi_started = false; s_wst = HAL_WIFI_OFF; }
}
bool hal_wifi_enabled(void) { return s_wifi_on; }
hal_wifi_state_t hal_wifi_state(char *ssid, size_t cap)
{
    if (ssid && cap) snprintf(ssid, cap, "%s", s_wssid);
    return s_wifi_on ? s_wst : HAL_WIFI_OFF;
}
typedef struct { hal_scan_cb_t cb; void *ud; hal_ap_t *aps; int n; } scan_job_t;
static void scan_done_ui(void *p) { scan_job_t *j = (scan_job_t *)p; j->cb(j->aps, j->n, j->ud); free(j->aps); free(j); }
static void scan_task(void *p)
{
    scan_job_t *j = (scan_job_t *)p;
    j->n = 0; j->aps = (hal_ap_t *)calloc(24, sizeof(hal_ap_t));
    if (s_wifi_started && esp_wifi_scan_start(NULL, true) == ESP_OK) {
        uint16_t n = 24; wifi_ap_record_t *rec = (wifi_ap_record_t *)calloc(n, sizeof(wifi_ap_record_t));
        if (rec && esp_wifi_scan_get_ap_records(&n, rec) == ESP_OK) {
            for (int i = 0; i < n; i++) {
                if (!rec[i].ssid[0]) continue;
                bool dup = false;
                for (int k = 0; k < j->n; k++) if (!strcmp(j->aps[k].ssid, (char *)rec[i].ssid)) { dup = true; break; }
                if (dup) continue;
                hal_ap_t *a = &j->aps[j->n++];
                snprintf(a->ssid, sizeof a->ssid, "%s", (char *)rec[i].ssid);
                a->rssi = rec[i].rssi; a->secure = rec[i].authmode != WIFI_AUTH_OPEN; a->band5g = rec[i].primary > 14;
            }
        }
        free(rec);
    }
    hal_ui_post(scan_done_ui, j);
    vTaskDelete(NULL);
}
void hal_wifi_scan_async(hal_scan_cb_t cb, void *ud)
{
    wifi_start();
    scan_job_t *j = (scan_job_t *)calloc(1, sizeof(scan_job_t)); j->cb = cb; j->ud = ud;
    xTaskCreate(scan_task, "wscan", 4096, j, 5, NULL);
}
typedef struct { char ssid[33], pass[65]; hal_result_cb_t cb; void *ud; bool ok; char msg[48]; } conn_job_t;
static void conn_ui(void *p) { conn_job_t *j = (conn_job_t *)p; if (j->cb) j->cb(j->ok, j->msg, j->ud); free(j); }
static void conn_task(void *p)
{
    conn_job_t *j = (conn_job_t *)p;
    wifi_config_t c = {0};
    snprintf((char *)c.sta.ssid, sizeof c.sta.ssid, "%s", j->ssid);
    snprintf((char *)c.sta.password, sizeof c.sta.password, "%s", j->pass);
    c.sta.threshold.authmode = j->pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    esp_wifi_set_storage(WIFI_STORAGE_FLASH);   /* 保存到 NVS，开机自动重连 */
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &c);
    xEventGroupClearBits(s_wev, EV_IP | EV_FAIL);
    s_wst = HAL_WIFI_CONNECTING; snprintf(s_wssid, sizeof s_wssid, "%s", j->ssid);
    esp_wifi_connect();
    EventBits_t b = xEventGroupWaitBits(s_wev, EV_IP | EV_FAIL, pdTRUE, pdFALSE, pdMS_TO_TICKS(15000));
    j->ok = (b & EV_IP) != 0;
    if (!j->ok) { s_wst = HAL_WIFI_FAILED; snprintf(j->msg, sizeof j->msg, (b & EV_FAIL) ? "密码错误或无法连接" : "连接超时"); }
    hal_ui_post(conn_ui, j);
    vTaskDelete(NULL);
}
void hal_wifi_connect_async(const char *ssid, const char *pass, hal_result_cb_t cb, void *ud)
{
    wifi_start();
    conn_job_t *j = (conn_job_t *)calloc(1, sizeof(conn_job_t));
    snprintf(j->ssid, sizeof j->ssid, "%s", ssid); snprintf(j->pass, sizeof j->pass, "%s", pass ? pass : "");
    j->cb = cb; j->ud = ud;
    xTaskCreate(conn_task, "wconn", 4096, j, 5, NULL);
}
void hal_wifi_forget(const char *ssid)
{
    (void)ssid;
    wifi_config_t c = {0};
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &c);
    s_wst = HAL_WIFI_IDLE; s_wssid[0] = 0;
}

/* ================= BLE 扫描（NimBLE） ================= */
static bool s_ble_on, s_ble_inited, s_ble_synced;
static hal_ble_dev_t s_bdev[24]; static int s_nb;
static hal_ble_cb_t s_bcb; static void *s_bud;
static SemaphoreHandle_t s_bmx;
typedef struct { hal_ble_dev_t d[24]; int n; bool done; hal_ble_cb_t cb; void *ud; } ble_post_t;
static void ble_ui(void *p) { ble_post_t *b = (ble_post_t *)p; if (b->cb) b->cb(b->d, b->n, b->done, b->ud); free(b); }
static void ble_report(bool done)
{
    ble_post_t *b = (ble_post_t *)malloc(sizeof(ble_post_t));
    xSemaphoreTake(s_bmx, portMAX_DELAY);
    memcpy(b->d, s_bdev, sizeof s_bdev); b->n = s_nb;
    xSemaphoreGive(s_bmx);
    b->done = done; b->cb = s_bcb; b->ud = s_bud;
    hal_ui_post(ble_ui, b);
}
static int gap_ev(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    if (ev->type == BLE_GAP_EVENT_DISC) {
        struct ble_hs_adv_fields f;
        char name[32] = {0};
        if (ble_hs_adv_parse_fields(&f, ev->disc.data, ev->disc.length_data) == 0 && f.name && f.name_len) {
            int n = f.name_len < 31 ? f.name_len : 31; memcpy(name, f.name, n);
        }
        char addr[18];
        const uint8_t *a = ev->disc.addr.val;
        snprintf(addr, sizeof addr, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
        xSemaphoreTake(s_bmx, portMAX_DELAY);
        int k;
        for (k = 0; k < s_nb; k++) if (!strcmp(s_bdev[k].addr, addr)) break;
        if (k == s_nb && s_nb < 24) { s_nb++; memset(&s_bdev[k], 0, sizeof s_bdev[k]); snprintf(s_bdev[k].addr, 18, "%s", addr); }
        if (k < 24) { s_bdev[k].rssi = ev->disc.rssi; s_bdev[k].addr_type = ev->disc.addr.type; if (name[0]) snprintf(s_bdev[k].name, 32, "%s", name); }
        xSemaphoreGive(s_bmx);
        static uint32_t last;
        uint32_t now = xTaskGetTickCount();
        if (now - last > pdMS_TO_TICKS(700)) { last = now; ble_report(false); }
    } else if (ev->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        ble_report(true);
    }
    return 0;
}
static void ble_sync(void) { s_ble_synced = true; }
static void ble_host_task(void *p) { (void)p; nimble_port_run(); nimble_port_freertos_deinit(); }
void hal_ble_enable(bool on)
{
    s_ble_on = on;
    if (on && !s_ble_inited) {
        if (nimble_port_init() != ESP_OK) { ESP_LOGW(TAG, "NimBLE 初始化失败"); return; }
        ble_hs_cfg.sync_cb = ble_sync;
        /* r2：配对（绑定）。显示屏可显示配对码并用按钮确认 → 数字比较；对方无输入输出时退回 Just Works */
        ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_YESNO;
        ble_hs_cfg.sm_bonding = 1;
        ble_hs_cfg.sm_mitm = 1;
        ble_hs_cfg.sm_sc = 1;
        ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
        ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
        ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
        ble_store_config_init();   /* 绑定信息存内存（未开 NIMBLE_NVS_PERSIST）；已配对列表另存 /data/bt_paired.json */
        nimble_port_freertos_init(ble_host_task);
        s_ble_inited = true;
    }
    if (!on && s_ble_inited && s_ble_synced) ble_gap_disc_cancel();
}
bool hal_ble_enabled(void) { return s_ble_on; }
void hal_ble_scan_async(int seconds, hal_ble_cb_t cb, void *ud)
{
    if (!s_ble_on) hal_ble_enable(true);
    s_bcb = cb; s_bud = ud; s_nb = 0;
    for (int i = 0; i < 20 && !s_ble_synced; i++) vTaskDelay(pdMS_TO_TICKS(50));
    if (!s_ble_synced) { ble_report(true); return; }
    struct ble_gap_disc_params dp = {0};
    dp.passive = 0; dp.filter_duplicates = 0; dp.itvl = 0x50; dp.window = 0x30;
    uint8_t own; ble_hs_id_infer_auto(0, &own);
    ble_gap_disc_cancel();
    if (ble_gap_disc(own, seconds * 1000, &dp, gap_ev, NULL) != 0) ble_report(true);
}

/* ================= BLE 配对 ================= */
typedef struct { hal_passkey_cb_t pk; hal_result_cb_t cb; void *ud; uint16_t conn; bool active; uint32_t code; bool ok; char msg[48]; } pair_t;
static pair_t s_pair;
static bool parse_addr(const char *s, uint8_t type, ble_addr_t *a)
{
    unsigned v[6];
    if (sscanf(s, "%x:%x:%x:%x:%x:%x", &v[5], &v[4], &v[3], &v[2], &v[1], &v[0]) != 6) return false;
    a->type = type; for (int i = 0; i < 6; i++) a->val[i] = (uint8_t)v[i];
    return true;
}
static void pair_done_ui(void *p) { (void)p; pair_t q = s_pair; s_pair.active = false; if (q.cb) q.cb(q.ok, q.msg, q.ud); }
static void pair_finish(bool ok, const char *msg)
{
    if (!s_pair.active) return;
    s_pair.ok = ok; snprintf(s_pair.msg, sizeof s_pair.msg, "%s", msg ? msg : "");
    hal_ui_post(pair_done_ui, NULL);
}
static void pk_ui(void *p) { (void)p; if (s_pair.pk) s_pair.pk(s_pair.code, s_pair.ud); else hal_ble_passkey_reply(true); }
static int pair_ev(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status) { pair_finish(false, "连接失败"); break; }
        s_pair.conn = ev->connect.conn_handle;
        if (ble_gap_security_initiate(s_pair.conn) != 0) { ble_gap_terminate(s_pair.conn, BLE_ERR_REM_USER_CONN_TERM); pair_finish(false, "对方不支持配对"); }
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        pair_finish(ev->enc_change.status == 0, ev->enc_change.status == 0 ? "" : "配对被拒绝");
        ble_gap_terminate(ev->enc_change.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        break;
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        if (ev->passkey.params.action == BLE_SM_IOACT_NUMCMP) { s_pair.code = ev->passkey.params.numcmp; hal_ui_post(pk_ui, NULL); }
        else if (ev->passkey.params.action == BLE_SM_IOACT_DISP) {
            struct ble_sm_io io = {.action = BLE_SM_IOACT_DISP, .passkey = (uint32_t)(esp_random() % 1000000)};
            s_pair.code = io.passkey; ble_sm_inject_io(s_pair.conn, &io); hal_ui_post(pk_ui, NULL);
        }
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        struct ble_gap_conn_desc d;
        if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &d) == 0) ble_store_util_delete_peer(&d.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    case BLE_GAP_EVENT_DISCONNECT:
        pair_finish(false, "连接已断开");
        break;
    default: break;
    }
    return 0;
}
void hal_ble_passkey_reply(bool accept)
{
    if (!s_pair.active) return;
    struct ble_sm_io io = {.action = BLE_SM_IOACT_NUMCMP, .numcmp_accept = accept};
    ble_sm_inject_io(s_pair.conn, &io);
    if (!accept) pair_finish(false, "已取消配对");
}
void hal_ble_pair_async(const char *addr, uint8_t type, hal_passkey_cb_t pk, hal_result_cb_t cb, void *ud)
{
    ble_addr_t a;
    if (!s_ble_synced || !parse_addr(addr, type, &a)) { if (cb) cb(false, "蓝牙未就绪", ud); return; }
    if (s_pair.active) { if (cb) cb(false, "正在配对其他设备", ud); return; }
    memset(&s_pair, 0, sizeof s_pair);
    s_pair.pk = pk; s_pair.cb = cb; s_pair.ud = ud; s_pair.active = true;
    ble_gap_disc_cancel();
    uint8_t own; ble_hs_id_infer_auto(0, &own);
    if (ble_gap_connect(own, &a, 10000, NULL, pair_ev, NULL) != 0) { s_pair.active = false; if (cb) cb(false, "无法连接", ud); }
}
void hal_ble_unpair(const char *addr, uint8_t type)
{
    ble_addr_t a;
    if (s_ble_synced && parse_addr(addr, type, &a)) ble_gap_unpair(&a);
}

/* ================= HTTP GET ================= */
typedef struct { char url[420]; char auth[230]; hal_http_cb_t cb; void *ud; int status; char *body; size_t len, cap; } get_job_t;
static esp_err_t get_ev(esp_http_client_event_t *e)
{
    get_job_t *j = (get_job_t *)e->user_data;
    if (e->event_id == HTTP_EVENT_ON_DATA && e->data_len > 0) {
        if (j->len + e->data_len + 1 > j->cap) {
            size_t nc = (j->len + e->data_len + 1) * 2;
            char *nb = (char *)heap_caps_realloc(j->body, nc, MALLOC_CAP_SPIRAM);
            if (!nb) return ESP_FAIL;
            j->body = nb; j->cap = nc;
        }
        memcpy(j->body + j->len, e->data, e->data_len); j->len += e->data_len; j->body[j->len] = 0;
    }
    return ESP_OK;
}
static void get_ui(void *p) { get_job_t *j = (get_job_t *)p; j->cb(j->status, j->body, j->len, j->ud); free(j->body); free(j); }
static void get_task(void *p)
{
    get_job_t *j = (get_job_t *)p;
    esp_http_client_config_t c = {.url = j->url, .event_handler = get_ev, .user_data = j, .timeout_ms = 12000, .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 2048};
    esp_http_client_handle_t h = esp_http_client_init(&c);
    j->status = -1;
    if (h && j->auth[0]) esp_http_client_set_header(h, "Authorization", j->auth);
    if (h && esp_http_client_perform(h) == ESP_OK) j->status = esp_http_client_get_status_code(h);
    if (h) esp_http_client_cleanup(h);
    hal_ui_post(get_ui, j);
    vTaskDelete(NULL);
}
void hal_http_get_async(const char *url, hal_http_cb_t cb, void *ud)
{
    get_job_t *j = (get_job_t *)calloc(1, sizeof(get_job_t));
    snprintf(j->url, sizeof j->url, "%s", url); j->cb = cb; j->ud = ud;
    xTaskCreate(get_task, "hget", 8192, j, 5, NULL);
}
void hal_http_get_auth_async(const char *url, const char *bearer, hal_http_cb_t cb, void *ud)
{
    get_job_t *j = (get_job_t *)calloc(1, sizeof(get_job_t));
    snprintf(j->url, sizeof j->url, "%s", url); j->cb = cb; j->ud = ud;
    if (bearer && *bearer) snprintf(j->auth, sizeof j->auth, "Bearer %s", bearer);
    xTaskCreate(get_task, "hget", 8192, j, 5, NULL);
}

/* ================= AI：流式 chat ================= */
#define MAXREQ 4
static volatile bool s_cancel[MAXREQ];
static int s_next_req;
typedef struct { int id; hal_ai_cfg_t cfg; char *body; hal_chat_cb_t cb; void *ud; } chat_job_t;
typedef struct { int id; char *delta; bool done; char err[64]; hal_chat_cb_t cb; void *ud; } chat_post_t;
static void chat_ui(void *p)
{
    chat_post_t *c = (chat_post_t *)p;
    if (!s_cancel[c->id]) c->cb(c->delta, c->done, c->err[0] ? c->err : NULL, c->ud);
    free(c->delta); free(c);
}
static void chat_post(chat_job_t *j, const char *delta, bool done, const char *err)
{
    chat_post_t *c = (chat_post_t *)calloc(1, sizeof(chat_post_t));
    c->id = j->id; c->delta = delta ? strdup(delta) : NULL; c->done = done; c->cb = j->cb; c->ud = j->ud;
    if (err) snprintf(c->err, sizeof c->err, "%s", err);
    hal_ui_post(chat_ui, c);
}
static void on_delta(const char *d, void *ud) { chat_post((chat_job_t *)ud, d, false, NULL); }
static esp_http_client_handle_t open_post(const hal_ai_cfg_t *cfg, const char *path, const char *ctype, int len, int timeout)
{
    char url[256]; ai_join_url(url, sizeof url, cfg->base, path);
    esp_http_client_config_t c = {.url = url, .method = HTTP_METHOD_POST, .timeout_ms = timeout, .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 4096, .buffer_size_tx = 2048};
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) return NULL;
    char auth[230]; snprintf(auth, sizeof auth, "Bearer %s", cfg->key);
    esp_http_client_set_header(h, "Authorization", auth);
    esp_http_client_set_header(h, "Content-Type", ctype);
    if (esp_http_client_open(h, len) != ESP_OK) { esp_http_client_cleanup(h); return NULL; }
    return h;
}
static void chat_task(void *p)
{
    chat_job_t *j = (chat_job_t *)p;
    char *body = ai_build_chat_body(j->cfg.model, j->body);
    const char *err = NULL; char ebuf[64];
    esp_http_client_handle_t h = open_post(&j->cfg, "/chat/completions", "application/json", strlen(body), 30000);
    if (!h) err = "无法连接 AI 服务";
    else {
        esp_http_client_write(h, body, strlen(body));
        esp_http_client_fetch_headers(h);
        int st = esp_http_client_get_status_code(h);
        if (st != 200) { snprintf(ebuf, sizeof ebuf, "AI 服务返回 %d", st); err = ebuf; }
        else {
            sse_parser_t *sp = (sse_parser_t *)malloc(sizeof(sse_parser_t)); sse_init(sp);
            char buf[512];
            while (!s_cancel[j->id] && !sp->done) {
                int n = esp_http_client_read(h, buf, sizeof buf);
                if (n <= 0) break;
                sse_feed(sp, buf, n, on_delta, j);
            }
            free(sp);
        }
        esp_http_client_close(h); esp_http_client_cleanup(h);
    }
    free(body);
    chat_post(j, NULL, true, err);
    free(j->body); free(j);
    vTaskDelete(NULL);
}
int hal_ai_chat_async(const hal_ai_cfg_t *cfg, const char *msgs, hal_chat_cb_t cb, void *ud)
{
    chat_job_t *j = (chat_job_t *)calloc(1, sizeof(chat_job_t));
    j->id = s_next_req++ % MAXREQ; s_cancel[j->id] = false;
    j->cfg = *cfg; j->body = strdup(msgs); j->cb = cb; j->ud = ud;
    xTaskCreate(chat_task, "chat", 10240, j, 5, NULL);
    return j->id;
}
void hal_ai_cancel(int h) { if (h >= 0 && h < MAXREQ) s_cancel[h] = true; }

/* ================= 录音 ================= */
#define REC_MAX_S 15
static int16_t *s_rec; static size_t s_rec_n; static volatile bool s_recording; static volatile float s_level;
static void rec_task(void *p)
{
    (void)p;
    int16_t buf[480];
    while (s_recording) {
        if (esp_codec_dev_read(s_codec, buf, sizeof buf) != ESP_CODEC_DEV_OK) { vTaskDelay(1); continue; }
        double e = 0;
        for (int i = 0; i < 480; i++) e += (double)buf[i] * buf[i];
        s_level = fminf(1.f, sqrtf((float)(e / 480)) / 6000.f);
        size_t room = SR * REC_MAX_S - s_rec_n;
        size_t k = room < 480 ? room : 480;
        memcpy(s_rec + s_rec_n, buf, k * 2); s_rec_n += k;
        if (!room) break;
    }
    s_recording = false;
    xSemaphoreGive(s_audio_mx);
    vTaskDelete(NULL);
}
bool hal_rec_start(void)
{
    if (s_recording) return true;
    if (xSemaphoreTake(s_audio_mx, pdMS_TO_TICKS(200)) != pdTRUE) return false;
    if (!audio_open()) { xSemaphoreGive(s_audio_mx); return false; }
    if (!s_rec) s_rec = (int16_t *)heap_caps_malloc(SR * REC_MAX_S * 2, MALLOC_CAP_SPIRAM);
    if (!s_rec) { xSemaphoreGive(s_audio_mx); return false; }
    s_rec_n = 0; s_recording = true;
    xTaskCreate(rec_task, "rec", 4096, NULL, 6, NULL);
    return true;
}
void hal_rec_stop(void) { s_recording = false; vTaskDelay(pdMS_TO_TICKS(40)); }
void hal_rec_cancel(void) { s_recording = false; vTaskDelay(pdMS_TO_TICKS(40)); s_rec_n = 0; }
float hal_rec_level(void) { return s_level; }

/* ================= STT：multipart 上传 WAV ================= */
typedef struct { hal_ai_cfg_t cfg; hal_text_cb_t cb; void *ud; char *text; char err[64]; } stt_job_t;
static void stt_ui(void *p) { stt_job_t *j = (stt_job_t *)p; j->cb(j->text, j->err[0] ? j->err : NULL, j->ud); free(j->text); free(j); }
static void wav_header(uint8_t *h, uint32_t bytes)
{
    uint32_t sr = SR, br = SR * 2;
    memcpy(h, "RIFF", 4); uint32_t v = 36 + bytes; memcpy(h + 4, &v, 4); memcpy(h + 8, "WAVEfmt ", 8);
    v = 16; memcpy(h + 16, &v, 4); uint16_t s = 1; memcpy(h + 20, &s, 2); memcpy(h + 22, &s, 2);
    memcpy(h + 24, &sr, 4); memcpy(h + 28, &br, 4); s = 2; memcpy(h + 32, &s, 2); s = 16; memcpy(h + 34, &s, 2);
    memcpy(h + 36, "data", 4); memcpy(h + 40, &bytes, 4);
}
static void stt_task(void *p)
{
    stt_job_t *j = (stt_job_t *)p;
    const char *B = "----kobiboundary7d1f";
    char pre[512], post[64];
    int pl = snprintf(pre, sizeof pre,
        "--%s\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\n%s\r\n"
        "--%s\r\nContent-Disposition: form-data; name=\"language\"\r\n\r\nzh\r\n"
        "--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"rec.wav\"\r\nContent-Type: audio/wav\r\n\r\n",
        B, j->cfg.model, B, B);
    int ql = snprintf(post, sizeof post, "\r\n--%s--\r\n", B);
    uint32_t bytes = s_rec_n * 2;
    uint8_t wh[44]; wav_header(wh, bytes);
    char ct[80]; snprintf(ct, sizeof ct, "multipart/form-data; boundary=%s", B);
    esp_http_client_handle_t h = open_post(&j->cfg, "/audio/transcriptions", ct, pl + 44 + bytes + ql, 30000);
    if (!h) snprintf(j->err, sizeof j->err, "无法连接语音识别服务");
    else {
        esp_http_client_write(h, pre, pl);
        esp_http_client_write(h, (char *)wh, 44);
        for (uint32_t o = 0; o < bytes; o += 4096) esp_http_client_write(h, (char *)s_rec + o, (bytes - o) < 4096 ? (bytes - o) : 4096);
        esp_http_client_write(h, post, ql);
        esp_http_client_fetch_headers(h);
        int st = esp_http_client_get_status_code(h);
        char *resp = (char *)calloc(1, 4096); int n = 0, r;
        while (n < 4095 && (r = esp_http_client_read(h, resp + n, 4095 - n)) > 0) n += r;
        if (st == 200) {
            /* {"text":"..."} */
            char *t = strstr(resp, "\"text\"");
            if (t && (t = strchr(t + 6, '"'))) {
                t++; char *e = t;
                while (*e && !(*e == '"' && e[-1] != '\\')) e++;
                *e = 0; j->text = strdup(t);
            }
            if (!j->text || !j->text[0]) snprintf(j->err, sizeof j->err, "没有听清，请再说一次");
        } else snprintf(j->err, sizeof j->err, "语音识别失败（%d）", st);
        free(resp);
        esp_http_client_close(h); esp_http_client_cleanup(h);
    }
    hal_ui_post(stt_ui, j);
    vTaskDelete(NULL);
}
void hal_stt_async(const hal_ai_cfg_t *cfg, hal_text_cb_t cb, void *ud)
{
    stt_job_t *j = (stt_job_t *)calloc(1, sizeof(stt_job_t)); j->cfg = *cfg; j->cb = cb; j->ud = ud;
    xTaskCreate(stt_task, "stt", 8192, j, 5, NULL);
}

/* ================= TTS：response_format=pcm（24kHz 16bit 单声道）边下边播 ================= */
static volatile bool s_tts_stop, s_tts_playing;
typedef struct { hal_ai_cfg_t cfg; char voice[32]; char *text; hal_result_cb_t cb; void *ud; bool ok; char msg[48]; } tts_job_t;
static void tts_ui(void *p) { tts_job_t *j = (tts_job_t *)p; if (j->cb) j->cb(j->ok, j->msg, j->ud); free(j->text); free(j); }
static void tts_task(void *p)
{
    tts_job_t *j = (tts_job_t *)p;
    s_tts_playing = true; s_tts_stop = false;
    char *body = (char *)malloc(strlen(j->text) * 2 + 256);
    /* 简单 JSON 转义 */
    char *esc = (char *)malloc(strlen(j->text) * 2 + 1), *o = esc;
    for (const char *s = j->text; *s; s++) { if (*s == '"' || *s == '\\') *o++ = '\\'; if (*s == '\n') { *o++ = ' '; continue; } *o++ = *s; }
    *o = 0;
    sprintf(body, "{\"model\":\"%s\",\"voice\":\"%s\",\"input\":\"%s\",\"response_format\":\"pcm\"}", j->cfg.model, j->voice, esc);
    free(esc);
    esp_http_client_handle_t h = open_post(&j->cfg, "/audio/speech", "application/json", strlen(body), 30000);
    if (!h) snprintf(j->msg, sizeof j->msg, "无法连接语音合成服务");
    else {
        esp_http_client_write(h, body, strlen(body));
        esp_http_client_fetch_headers(h);
        int st = esp_http_client_get_status_code(h);
        if (st != 200) snprintf(j->msg, sizeof j->msg, "语音合成失败（%d）", st);
        else if (xSemaphoreTake(s_audio_mx, pdMS_TO_TICKS(2000)) == pdTRUE) {
            if (audio_open()) {
                bsp_board_pa_set(true);
                char buf[2048]; int n, carry = 0; bool first = true;
                while (!s_tts_stop && (n = esp_http_client_read(h, buf + carry, sizeof buf - carry)) > 0) {
                    n += carry;
                    int off = 0;
                    if (first && n >= 44 && !memcmp(buf, "RIFF", 4)) off = 44;   /* 兼容返回 WAV 的服务 */
                    first = false;
                    int even = (n - off) & ~1;
                    play_pcm((int16_t *)(buf + off), even / 2);
                    carry = (n - off) - even;
                    if (carry) buf[0] = buf[off + even];
                }
                vTaskDelay(pdMS_TO_TICKS(80));
                bsp_board_pa_set(false);
                j->ok = true;
            }
            xSemaphoreGive(s_audio_mx);
        }
        esp_http_client_close(h); esp_http_client_cleanup(h);
    }
    free(body);
    s_tts_playing = false;
    hal_ui_post(tts_ui, j);
    vTaskDelete(NULL);
}
void hal_tts_async(const hal_ai_cfg_t *cfg, const char *voice, const char *text, hal_result_cb_t cb, void *ud)
{
    tts_job_t *j = (tts_job_t *)calloc(1, sizeof(tts_job_t));
    j->cfg = *cfg; snprintf(j->voice, sizeof j->voice, "%s", voice && *voice ? voice : "nova");
    j->text = strdup(text); j->cb = cb; j->ud = ud;
    xTaskCreate(tts_task, "tts", 8192, j, 5, NULL);
}
void hal_tts_stop(void) { s_tts_stop = true; }
bool hal_tts_playing(void) { return s_tts_playing; }

/* ================= 存储 ================= */
static wl_handle_t s_wl = WL_INVALID_HANDLE;
static void data_mount(void)
{
    esp_vfs_fat_mount_config_t mc = {.format_if_mount_failed = true, .max_files = 6, .allocation_unit_size = 4096};
    if (esp_vfs_fat_spiflash_mount_rw_wl("/data", "storage", &mc, &s_wl) != ESP_OK) ESP_LOGW(TAG, "用户数据分区挂载失败");
}
void hal_storage_info(hal_storage_t *o)
{
    memset(o, 0, sizeof *o);
    uint32_t fs = 0; esp_flash_get_size(NULL, &fs); o->flash_total = fs;
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (run) {
        o->app_part = run->size;
        esp_partition_pos_t pos = {.offset = run->address, .size = run->size};
        esp_image_metadata_t md;
        if (esp_image_get_metadata(&pos, &md) == ESP_OK) o->app_size = md.image_len;
    }
    uint64_t tot = 0, fr = 0;
    if (s_wl != WL_INVALID_HANDLE && esp_vfs_fat_info("/data", &tot, &fr) == ESP_OK) { o->data_total = (uint32_t)tot; o->data_used = (uint32_t)(tot - fr); }
    bsp_sdcard_info_t sd;
    if (bsp_sdcard_get_info(&sd) == ESP_OK && sd.mounted) { o->sd_present = true; o->sd_total = sd.total_bytes; o->sd_free = sd.free_bytes; }
}
void hal_device_info(hal_devinfo_t *o)
{
    esp_chip_info_t ci; esp_chip_info(&ci);
    snprintf(o->chip, sizeof o->chip, "ESP32-C5 v%d.%d", ci.revision / 100, ci.revision % 100);
    snprintf(o->idf, sizeof o->idf, "%s", esp_get_idf_version());
    uint8_t m[6]; esp_read_mac(m, ESP_MAC_WIFI_STA);
    snprintf(o->mac, sizeof o->mac, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
    o->psram_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    o->psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    o->sram_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
}
void hal_restart(void) { esp_restart(); }

/* ================= BOOT 键：短按熄屏 / 唤醒；长按 2 秒翻转屏幕方向（显示+触摸转 180°）并重启 =================
 * BOOT(GPIO28) 是下载模式引脚，复位时按住会进入下载模式，所以翻转改为开机后长按。 */
static void flip_and_restart(void)
{
    nvs_handle_t h; int32_t v = 0;
    if (nvs_open("kobi", NVS_READWRITE, &h) == ESP_OK) {
        nvs_get_i32(h, "flip", &v); nvs_set_i32(h, "flip", !v); nvs_commit(h); nvs_close(h);
    }
    ESP_LOGW(TAG, "BOOT 长按：屏幕方向翻转 = %d，重启", (int)!v);
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}
static void boot_key(void *arg)
{
    (void)arg;
    extern void kui_screen_off(bool off);
    uint32_t last = bsp_user_button_get_press_count();
    static bool off;
    int held_ms = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(60));
        bool down = false;
        if (bsp_button_get_pressed(BSP_BUTTON_ID_BOOT, &down) == ESP_OK && down) {
            held_ms += 60;
            if (held_ms >= 2000) flip_and_restart();
            continue;   /* 按住期间不处理短按 */
        }
        held_ms = 0;
        uint32_t n = bsp_user_button_get_press_count();
        if (n != last) {
            last = n; off = !off;
            if (bsp_display_lock(UINT32_MAX)) { kui_screen_off(off); bsp_display_unlock(); }
        }
    }
}

void hal_esp_init(void)
{
    s_audio_mx = xSemaphoreCreateMutex();
    s_bmx = xSemaphoreCreateMutex();
    s_wev = xEventGroupCreate();
    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, wifi_ev, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_ev, NULL);
    data_mount();
    time_init();
}
void hal_esp_post_ui(void)
{
    extern kobi_settings_t g_set;
    hal_volume_set(g_set.volume);
    hal_wifi_enable(g_set.wifi_on);
    if (g_set.bt_on) hal_ble_enable(true);
    xTaskCreate(boot_key, "bootkey", 3072, NULL, 3, NULL);
}
const char *hal_data_dir(void) { return "/data"; }
