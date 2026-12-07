/* Kobi OS 平台抽象层：UI 只通过这里访问硬件和网络。
 * 真机实现：main/hal_esp.c；模拟器实现：sim/hal_sim.c。
 * 所有 *_async 回调都在 UI（LVGL）线程里执行。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- 设置存储（键值，真机 = NVS，模拟器 = 内存/文件） ---------- */
bool   hal_kv_get_str(const char *key, char *out, size_t cap);
void   hal_kv_set_str(const char *key, const char *val);
int32_t hal_kv_get_i32(const char *key, int32_t def);
void   hal_kv_set_i32(const char *key, int32_t v);
void   hal_kv_erase_all(void);

/* ---------- 显示 / 声音 ---------- */
void hal_backlight_set(int percent);       /* 0..100 */
void hal_volume_set(int percent);          /* 0..100 */
void hal_beep(void);                       /* 单次提示音 */

/* ---------- 时间 ---------- */
void hal_time_now(struct tm *out);         /* 本地时间（Asia/Shanghai 默认） */
bool hal_time_synced(void);                /* 是否已通过 SNTP 校时 */

/* ---------- 传感器 ---------- */
bool hal_env_read(float *temp_c, float *rh);           /* SHTC3 */
bool hal_imu_read(float *ax, float *ay, float *az);    /* QMI8658，单位 g */
bool hal_battery_voltage(float *v);

/* ---------- Wi-Fi ---------- */
typedef struct { char ssid[33]; int8_t rssi; bool secure; bool band5g; } hal_ap_t;
typedef enum { HAL_WIFI_OFF, HAL_WIFI_IDLE, HAL_WIFI_CONNECTING, HAL_WIFI_CONNECTED, HAL_WIFI_FAILED } hal_wifi_state_t;
void hal_wifi_enable(bool on);
bool hal_wifi_enabled(void);
hal_wifi_state_t hal_wifi_state(char *ssid_out, size_t cap);   /* 当前状态与已连接 SSID */
typedef void (*hal_scan_cb_t)(const hal_ap_t *aps, int n, void *ud);
void hal_wifi_scan_async(hal_scan_cb_t cb, void *ud);
typedef void (*hal_result_cb_t)(bool ok, const char *msg, void *ud);
void hal_wifi_connect_async(const char *ssid, const char *pass, hal_result_cb_t cb, void *ud);
void hal_wifi_forget(const char *ssid);

/* ---------- 蓝牙（BLE 扫描） ---------- */
typedef struct { char name[32]; char addr[18]; int8_t rssi; uint8_t addr_type; } hal_ble_dev_t;
typedef void (*hal_ble_cb_t)(const hal_ble_dev_t *devs, int n, bool done, void *ud);
void hal_ble_enable(bool on);
bool hal_ble_enabled(void);
void hal_ble_scan_async(int seconds, hal_ble_cb_t cb, void *ud);
/* BLE 配对（绑定）：连接 → 发起加密配对 → 成功后断开。数字比较时 passkey_cb 在 UI 线程回调，用户确认后调 hal_ble_passkey_reply */
typedef void (*hal_passkey_cb_t)(uint32_t code, void *ud);
void hal_ble_pair_async(const char *addr, uint8_t addr_type, hal_passkey_cb_t pk, hal_result_cb_t cb, void *ud);
void hal_ble_passkey_reply(bool accept);
void hal_ble_unpair(const char *addr, uint8_t addr_type);

/* ---------- HTTP（天气等） ---------- */
typedef void (*hal_http_cb_t)(int status, const char *body, size_t len, void *ud);
void hal_http_get_async(const char *url, hal_http_cb_t cb, void *ud);
/* 带 Authorization: Bearer 的 GET（模型列表 / 测试连接） */
void hal_http_get_auth_async(const char *url, const char *bearer, hal_http_cb_t cb, void *ud);

/* ---------- AI：OpenAI 兼容接口 ---------- */
typedef struct {
    char base[160];   /* https://api.openai.com/v1 */
    char key[200];
    char model[64];
} hal_ai_cfg_t;
/* 流式 chat。delta 回调可能多次；结束时 done=true（err 非空表示失败）。返回请求句柄，可取消。 */
typedef void (*hal_chat_cb_t)(const char *delta, bool done, const char *err, void *ud);
int  hal_ai_chat_async(const hal_ai_cfg_t *cfg, const char *messages_json, hal_chat_cb_t cb, void *ud);
void hal_ai_cancel(int handle);
/* 录音（按住说话） */
bool hal_rec_start(void);
void hal_rec_stop(void);              /* 停止并保留数据 */
void hal_rec_cancel(void);
float hal_rec_level(void);            /* 0..1 当前音量，用于波形 */
/* STT：上传刚才的录音，回调识别文本 */
typedef void (*hal_text_cb_t)(const char *text, const char *err, void *ud);
void hal_stt_async(const hal_ai_cfg_t *cfg, hal_text_cb_t cb, void *ud);
/* TTS：请求语音并播放；done 回调在播放结束 / 失败 / 停止时调用 */
void hal_tts_async(const hal_ai_cfg_t *cfg, const char *voice, const char *text, hal_result_cb_t cb, void *ud);
void hal_tts_stop(void);
bool hal_tts_playing(void);

/* ---------- 存储 ---------- */
typedef struct {
    uint32_t flash_total, app_size, app_part, data_total, data_used;
    bool sd_present; uint64_t sd_total, sd_free;
} hal_storage_t;
void hal_storage_info(hal_storage_t *out);

/* ---------- 设备信息 ---------- */
typedef struct { char chip[32]; char idf[24]; char mac[20]; uint32_t psram_total, psram_free, sram_free; } hal_devinfo_t;
void hal_device_info(hal_devinfo_t *out);
void hal_restart(void);
const char *hal_data_dir(void);   /* 用户数据目录（真机 /data FAT 分区） */

/* 在 UI 线程执行（真机：lv_async_call + 锁；模拟器：直接排队） */
void hal_ui_post(void (*fn)(void *), void *arg);

#ifdef __cplusplus
}
#endif
