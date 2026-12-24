/* Kobi OS 平台抽象层：UI 只通过这里访问硬件和网络。
 * 真机实现：main/hal_esp.c；模拟器实现：sim/hal_sim.c。
 * 所有 *_async 回调都在 UI（LVGL）线程里执行。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <time.h>
#include "kprov.h"   /* r4.2：供应商抽象层（ai_prov_t、kp_stream_t） */

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- 设置存储（键值，真机 = NVS，模拟器 = 内存/文件） ---------- */
bool   hal_kv_get_str(const char *key, char *out, size_t cap);
void   hal_kv_set_str(const char *key, const char *val);
bool   hal_kv_set_str_checked(const char *key, const char *val);   /* durable before one-shot notifications */
int32_t hal_kv_get_i32(const char *key, int32_t def);
void   hal_kv_set_i32(const char *key, int32_t v);
void   hal_kv_erase_all(void);
/* r3：不立即提交的写入 + 批量提交（设置差量保存用） */
void   hal_kv_set_str_nc(const char *key, const char *val);
void   hal_kv_set_i32_nc(const char *key, int32_t v);
void   hal_kv_erase(const char *key);
void   hal_kv_commit(void);
uint32_t hal_kv_failures(void);

/* ---------- 显示 / 声音 ---------- */
void hal_backlight_set(int percent);       /* 0..100 */
void hal_volume_set(int percent);          /* 0..100 */
void hal_beep(void);                       /* 单次提示音（r3：音频忙时 8 秒内补播） */

/* ---------- 时间 ---------- */
void hal_time_now(struct tm *out);         /* 本地时间（Asia/Shanghai 默认） */
bool hal_time_set_unix(int64_t unix_sec);    /* r4.3.2：App 对时（系统时间 + RTC） */
enum { HAL_MIC_UNKNOWN = 0, HAL_MIC_OK = 1, HAL_MIC_BUSY = 2, HAL_MIC_CODEC = 3, HAL_MIC_NOMEM = 4 };
int  hal_mic_state(void);                   /* r4.3.2：麦克风最近一次启动结果 HAL_MIC_* */
bool hal_time_synced(void);                /* 是否已通过 SNTP 校时 */
/* 校时来源：0 不可信 / 未校时，1 RTC，2 SNTP，3 手机；时区（分钟偏移） */
int  hal_time_source(void);
void hal_time_set_tz(int minutes);
/* r4.0 clock.ntp：开/关 SNTP 自动校时（关掉后只用 RTC，已校好的时间保留）；可重复调用，状态不变时不做事 */
void hal_time_ntp_enable(bool on);
bool hal_time_ntp_enabled(void);
bool hal_rtc_read(struct tm *out);

/* ---------- 传感器 ---------- */
bool hal_env_poll(void); /* 新样本可用时返回一次 true，包括采样失败 */
bool hal_env_read(float *temp_c, float *rh);           /* SHTC3 */
typedef enum {
    HAL_IMU_STARTING, HAL_IMU_READY, HAL_IMU_RETRY, HAL_IMU_MISSING, HAL_IMU_DISABLED, HAL_IMU_RESOURCE
} hal_imu_state_t;
void hal_imu_stream_set(bool active);
/* Non-blocking. Only READY fills axes; seq advances once per real bus sample. */
hal_imu_state_t hal_imu_stream_latest(float *ax, float *ay, float *az, uint32_t *seq);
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
/* r3：已存网络（最多 5 个，连通后才写入）；返回个数 */
int  hal_wifi_saved(char (*ssids)[33], int max);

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
/* r3：真实绑定列表（NimBLE 持久化），返回个数；蓝牙未就绪返回 -1 */
int  hal_ble_bonded(char (*addrs)[18], int max);

/* ---------- HTTP（天气等） ---------- */
/* status：HTTP 状态；-1 网络失败；-2 响应超出预算（r3） */
typedef void (*hal_http_cb_t)(int status, const char *body, size_t len, void *ud);
void hal_http_get_async(const char *url, hal_http_cb_t cb, void *ud);
/* r4.2：通用 HTTPS 请求（供应商连通性测试 / ASR / TTS）。req 由 kprov 构造（URL、头、体），调用即复制；
 * 回调在 UI 线程：status（<0 网络失败，-2 超时）、响应体前 cap 字节（文本以 0 结尾）、want_hdr 的值（可空） */
/* PCM 合成探测（请求 Content-Type）完整读取，只返回 len，不保留 body。 */
typedef void (*hal_req_cb_t)(int status, const char *body, size_t len, const char *hdr_val, void *ud);
void hal_http_req_async(const kp_req_t *req, size_t cap, const char *want_hdr, hal_req_cb_t cb, void *ud);
/* r4.2 资源分区：把 res 分区映射进地址空间（设备 esp_partition_mmap，只读、不占 RAM；模拟器读文件）。失败 *base=NULL */
void hal_res_map(const uint8_t **base, size_t *len);
uint32_t hal_us(void);                     /* 微秒计时（帧统计） */
uint32_t hal_cpu_mhz(void);                /* r4.3.1：当前 CPU 频率（性能日志） */
void hal_perf_line(const char *s);         /* r4.3.1：性能日志一行（设备：串口 ESP_LOGI；模拟器：stdout） */
/* r4.2：固件分区信息（诊断页 / 诊断包） */
typedef struct { char running[16], next[16], state[16]; uint32_t run_addr, run_size, res_addr, res_size; } hal_partinfo_t;
void hal_part_info(hal_partinfo_t *o);
/* 带 Authorization: Bearer 的 GET（模型列表 / 测试连接） */
void hal_http_get_auth_async(const char *url, const char *bearer, hal_http_cb_t cb, void *ud);

/* ---------- AI：OpenAI 兼容接口 ---------- */
typedef struct {
    char base[160];   /* https://api.openai.com/v1 */
    char key[200];
    char model[64];
    char preset[12];  /* r4.2：服务商预设 id（anthropic / gemini 走原生接口；空 = 按 base 判断） */
} hal_ai_cfg_t;
/* 流式 chat（r3）：delta 回调可能多次；思考中（只有推理内容）回调 delta=NULL done=false err=HAL_CHAT_THINKING；
 * 结束 done=true，err 为 ai_err_t（0 成功，AE_CUT 中断，AE_TOOLONG 事件超长…）。返回请求序号（不重复），可取消。 */
#define HAL_CHAT_THINKING (-1)
typedef void (*hal_chat_cb_t)(const char *delta, bool done, int err, void *ud);
uint32_t hal_ai_chat_async(const hal_ai_cfg_t *cfg, const char *messages_json, int max_tokens, hal_chat_cb_t cb, void *ud);
void hal_ai_cancel(uint32_t handle);
/* r4.2：经 kprov 的通用 LLM 请求（OpenAI 兼容 / Anthropic / Gemini），可带工具（OpenAI tools 数组）。
 * tcb（可空）在最终 done 之前于 UI 线程调用一次：s 为本轮流解析结果（含工具调用，调用方 kp_stream_free + free），
 * http_status 非 200 时 err_body 为服务端错误体前 2 KB（用于识别「模型不支持 tools」）。还没收到正文时按 kp_retry_delay 重试一次。 */
typedef void (*hal_tools_cb_t)(kp_stream_t *s, int http_status, const char *err_body, void *ud);
uint32_t hal_llm_async(const ai_prov_t *p, const char *messages_json, const char *tools_json, int max_tokens, bool low_latency, hal_chat_cb_t cb, hal_tools_cb_t tcb, void *ud);
/* 录音（按住说话） */
bool hal_rec_start(void);
void hal_rec_stop(void);              /* 停止并保留数据 */
void hal_rec_cancel(void);
float hal_rec_level(void);            /* 0..1 当前音量，用于波形 */
bool hal_rec_limit_hit(void);         /* 已到 15 秒上限 */
/* STT（r3）：调用时复制一份录音（独立音频块），lang 为 NULL 表示自动 */
typedef void (*hal_text_cb_t)(const char *text, const char *err, void *ud);
void hal_stt_async(const hal_ai_cfg_t *cfg, const char *lang, hal_text_cb_t cb, void *ud);
/* r3：录音另存 / 回放（语音备忘、自检） */
bool hal_rec_save_wav(const char *path, int *ms);       /* 把最近一次录音写成 WAV */
void hal_play_wav_async(const char *path, hal_result_cb_t cb, void *ud);
void hal_stt_file_async(const hal_ai_cfg_t *cfg, const char *path, const char *lang, hal_text_cb_t cb, void *ud);
float hal_rec_peak(void);             /* 最近一次录音的峰值 0..1（自检判定麦克风） */
/* TTS：请求语音并播放；done 回调在播放结束 / 失败 / 停止时调用 */
/* speed：语速倍率（r4.0 voice.ttsSpeed 换算，0.5–2；1 = 不带 speed 字段，兼容不认这个字段的服务商） */
void hal_tts_async(const hal_ai_cfg_t *cfg, const char *voice, const char *text, float speed, hal_result_cb_t cb, void *ud);
void hal_tts_stop(void);
bool hal_tts_playing(void);

/* ---------- 存储 ---------- */
typedef struct {
    uint32_t flash_total, app_size, app_part, data_total, data_used;
    bool sd_present; uint64_t sd_total, sd_free;
} hal_storage_t;
void hal_storage_info(hal_storage_t *out);
const char *hal_sd_dir(void);           /* r3：SD 挂载点（同时占用一个租约，用完 hal_sd_release），未插卡返回 NULL */
void hal_sd_release(void);
bool hal_data_readonly(void);           /* 数据分区挂载异常：已停写 */
bool hal_data_format(void);             /* 用户确认后格式化数据分区 */

/* ---------- 设备信息 ---------- */
typedef struct { char chip[32]; char idf[24]; char mac[20]; uint32_t psram_total, psram_free, sram_free; } hal_devinfo_t;
void hal_device_info(hal_devinfo_t *out);
void hal_restart(void);
/* r3：恢复出厂（清 Wi-Fi 驱动凭据、BLE 绑定、全部 NVS 与 /data，核对后重启）；返回 false 表示核对失败（不重启） */
bool hal_factory_reset(void);
/* r3：启动记录 */
typedef struct { int last_stage; int reset_reason; int crash_streak; bool safe_mode; bool coredump; uint32_t heap_min_int, heap_min_psram, largest_int; } hal_bootinfo_t;
void hal_boot_info(hal_bootinfo_t *o);
const char *hal_reset_reason_text(int r);
bool hal_coredump_export(const char *path);
/* r4.3 崩溃转储回传：整份读出（PSRAM，调用者 free）、擦除、摘要（present/reason/state/size/fw/elfSha256/summary，不含内存内容） */
bool hal_coredump_raw(uint8_t **buf, size_t *n);
void hal_coredump_erase(void);
void hal_coredump_info(void *cjson_obj);
bool hal_wifi_sta_pass(char *out, size_t cap);   /* 当前 STA 密码（只用于转储脱敏，不外传） */
/* r3：OTA */
typedef void (*hal_ota_cb_t)(int stage, int pct, const char *msg, void *ud);   /* stage 0 检查结果 1 下载中 2 完成（将重启）-1 失败 */
void hal_ota_check_async(const char *meta_url, hal_ota_cb_t cb, void *ud);
void hal_ota_install_async(hal_ota_cb_t cb, void *ud);   /* 安装上次检查通过的版本 */
/* r4.2 正式 OTA（kota）：上次检查通过的版本（返回 1）；key 1 正式签名 2 开发签名。hal_ptab_id：设备实际分区表核对结果 */
int hal_ota_checked(char *ver, size_t vn, uint32_t *size, int *key);
const char *hal_ptab_id(void);
void hal_ota_invalidate(void);
uint32_t hal_ota_ticket(void);
int hal_ota_state(void); /* -1 unknown, 0 stable, 1 pending */
bool hal_ota_mark_valid(void);                           /* 健康检查通过后确认新版本 */
bool hal_ota_pending_verify(void);
/* r3：配网 / 网页管理（SoftAP 或局域网 HTTP 服务，限时 + 配对码） */
typedef void (*hal_web_req_t)(const char *method, const char *path, const char *body, char **resp, const char **ctype, int *status);
bool hal_web_start(bool softap, int minutes, const char *pair_code, hal_web_req_t handler);
void hal_web_stop(void);
bool hal_web_running(char *addr, size_t cap);
/* r3：自检用 */
void hal_heap_info(uint32_t *int_free, uint32_t *int_min, uint32_t *psram_free, uint32_t *psram_min);
const char *hal_data_dir(void);
/* r4.0 设备管理协议 v1 */
bool hal_api_running(void);                 /* /api/v1 服务在跑 */
void hal_mdns_set_paired(bool paired);      /* r4.0：mDNS TXT paired=0|1（API.md §1）；mDNS 还没起时记下，起来时带上 */
/* r4.1 */
bool hal_rng_ok(void);                      /* 随机源可靠（真机：Wi-Fi 射频已开启时 esp_fill_random 为真随机）；否则拒绝配对 */
void hal_mdns_set_pair_window(bool open);   /* mDNS TXT pw=0|1（配对窗口） */
/* OTA 健康：本次开机的确认结果与原因（/info.health；原因在下一次开机仍可读） */
typedef struct { char ota[16]; char reason[96]; uint32_t degraded; } hal_health_t;
void hal_health_get(hal_health_t *h);
void hal_ui_heartbeat(void);                /* UI 线程每秒调用：健康确认据此判断界面仍响应 */
int64_t hal_unix_now(void);                /* r4.1：Unix 秒（与 hal_time_now 同一时钟；真机 = time(NULL)，模拟器 = 模拟时钟 + 真实流逝秒数） */
const char *hal_softap_pass(void);          /* 配网热点 WPA2 密码（屏幕显示），未开热点为空 */
void hal_ip_str(char *out, size_t cap);
int  hal_wifi_rssi(void);
const char *hal_ota_push_begin(const char *board, const char *ver, uint32_t size, const char *sha256_hex, const char *sig_b64);
const char *hal_ota_push_write(const void *d, size_t n);
const char *hal_ota_push_commit(void);
void hal_ota_push_abort(void);
/* r4.3.2 城市搜索（wx_geo_search）：在独立任务（PSRAM 16 KB 栈）里联网，不占 HTTP / UI 任务的栈。
 * async：结果投递回 UI 线程；n 同 wx_geo_search（-1 网络失败、-2 太短）。sync：只在 HTTP 任务里用，最多等 timeout_ms。 */
typedef void (*hal_geo_cb_t)(int n, const wx_place_t *res, void *ud);
void hal_geo_search_async(const char *q, hal_geo_cb_t cb, void *ud);
int  hal_geo_search_sync(const char *q, wx_place_t *out, int max, int timeout_ms);
/* One weather job at a time. Work runs off the UI thread and cannot touch LVGL. */
bool hal_weather_run(void (*work)(void *), void *arg);
char *hal_http_get_sync(const char *url, int *status);   /* 只在 HTTP 任务里用；模拟器返回 NULL */   /* 用户数据目录（真机 /data FAT 分区） */

/* 在 UI 线程执行（真机：lv_async_call + 锁；模拟器：直接排队） */
bool hal_ui_post_chat_ordered(void (*fn)(void *), void *arg); /* 终态与文字增量 FIFO */
bool hal_ui_post(void (*fn)(void *), void *arg);   /* r4.1：投递失败（内存不足）返回 false，调用方负责回收 */
uint32_t hal_rand(void);

#ifdef __cplusplus
}
#endif
