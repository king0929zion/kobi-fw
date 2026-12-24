/* Kobi OS 平台层（真机，r3）：NVS、背光、音频（提示音补播、录音、回放、WAV）、SNTP+RTC、传感器、BLE（持久化绑定、单一终态）、
 * 存储（FAT 挂载策略、SD）、设备信息、启动记录、core dump、恢复出厂、BOOT 键。网络部分见 hal_esp_net.c。 */
#include "hal_priv.h"
#include <stdatomic.h>
#include "kobi_r41.h"
#include "bsp/esp-bsp.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "freertos/task.h"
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
#include "esp_sntp.h"
#include "esp_vfs_fat.h"
#include "esp_timer.h"
#include "esp_attr.h"
#include "esp_core_dump.h"
#include "esp_wifi.h"
#include "wear_levelling.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "lvgl.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "esp_random.h"
#include "esp_pm.h"
#include "esp_private/esp_clk.h"
void ble_store_config_init(void);

const char *TAG_HAL = "hal";
#define TAG TAG_HAL

/* ================= UI 线程投递 ================= */
typedef struct { void (*fn)(void *); void *arg; } post_t;
/* The delivery timer is created once, not under memory pressure. All producers
 * serialize on the display lock. A bounded batch keeps touch events responsive. */
enum { POST_N=64, POST_RESERVED=16 };
static post_t mailbox[POST_N];
static unsigned post_head, post_count;
static lv_timer_t *delivery;
static void deliver(lv_timer_t *t)
{
    unsigned n=post_count>24?24:post_count;
    while (n--) {
        post_t job=mailbox[post_head];
        post_head=(post_head+1)%POST_N; post_count--;
        job.fn(job.arg);
    }
    if (!post_count) lv_timer_pause(t);
}
bool hal_delivery_init(void)
{
    delivery=lv_timer_create(deliver,8,NULL);
    if (delivery) lv_timer_pause(delivery);
    return delivery!=NULL;
}
static bool enqueue(void (*fn)(void *),void *arg,unsigned cap)
{
    if (!fn || !delivery || !bsp_display_lock(UINT32_MAX)) return false;
    bool ok=post_count<cap;
    if (ok) {
        mailbox[(post_head+post_count)%POST_N]=(post_t){fn,arg};
        if (!post_count++) {lv_timer_resume(delivery);lv_timer_ready(delivery);}
    }
    bsp_display_unlock();
    return ok;
}
bool hal_ui_post(void (*fn)(void *),void *arg)
{
    if (enqueue(fn,arg,POST_N-RQ_SLOTS)) return true;
    if (!fn || !bsp_display_lock(UINT32_MAX)) return false;
    bool ok=lv_async_call(fn,arg)==LV_RESULT_OK;
    bsp_display_unlock();
    return ok;
}
bool hal_ui_post_chat_ordered(void (*fn)(void *),void *arg)
{
    return enqueue(fn,arg,POST_N);
}
bool hal_ui_post_fragment(void (*fn)(void *),void *arg)
{
    for (int n=0;n<12;n++) {
        if (enqueue(fn,arg,POST_N-POST_RESERVED)) return true;
        vTaskDelay(pdMS_TO_TICKS(8)+1);
    }
    return false;
}
bool hal_ui_post_result(void (*fn)(void *),void *arg)
{
    /* Worker tasks only. Never block LVGL waiting for its own queue. */
    while (delivery && !enqueue(fn,arg,POST_N-RQ_SLOTS)) vTaskDelay(pdMS_TO_TICKS(8)+1);
    return delivery!=NULL;
}
uint32_t hal_rand(void) { return esp_random(); }

/* ================= 设置存储（NVS） =================
 * r3：设置页走 *_nc + hal_kv_commit 批量提交（只写变更项）；其余零散调用保持即时提交。 */
static nvs_handle_t s_nvs;
static _Atomic uint32_t s_kv_errors;
uint32_t hal_kv_failures(void) { return s_kv_errors; }
static bool nvs_ok(void) { if (!s_nvs) return nvs_open("kobi", NVS_READWRITE, &s_nvs) == ESP_OK; return true; }
bool hal_kv_get_str(const char *key, char *out, size_t cap) { size_t n = cap; return nvs_ok() && nvs_get_str(s_nvs, key, out, &n) == ESP_OK; }
void hal_kv_set_str_nc(const char *key, const char *val) { if (!nvs_ok() || nvs_set_str(s_nvs, key, val)!=ESP_OK) s_kv_errors++; }
void hal_kv_set_i32_nc(const char *key, int32_t v) { if (!nvs_ok() || nvs_set_i32(s_nvs, key, v)!=ESP_OK) s_kv_errors++; }
void hal_kv_commit(void) { if (!nvs_ok() || nvs_commit(s_nvs)!=ESP_OK) s_kv_errors++; }
void hal_kv_set_str(const char *key, const char *val) { hal_kv_set_str_nc(key, val); hal_kv_commit(); }
bool hal_kv_set_str_checked(const char *key, const char *val)
{
    return nvs_ok() && nvs_set_str(s_nvs, key, val) == ESP_OK && nvs_commit(s_nvs) == ESP_OK;
}
int32_t hal_kv_get_i32(const char *key, int32_t def) { int32_t v = def; if (nvs_ok()) nvs_get_i32(s_nvs, key, &v); return v; }
void hal_kv_set_i32(const char *key, int32_t v) { hal_kv_set_i32_nc(key, v); hal_kv_commit(); }
void hal_kv_erase(const char *key) { if (nvs_ok()) nvs_erase_key(s_nvs, key); }
void hal_kv_erase_all(void) { if (nvs_ok()) { nvs_erase_all(s_nvs); nvs_commit(s_nvs); } }

/* ================= 启动记录（RTC 保留内存 + NVS） ================= */
static RTC_NOINIT_ATTR int s_stage_rtc;
static RTC_NOINIT_ATTR uint32_t s_stage_magic;
static hal_bootinfo_t s_boot;
void hal_boot_stage(int stage)
{
    s_stage_rtc = stage; s_stage_magic = 0x4B4F4249;
    nvs_handle_t h;
    if (nvs_open("kobiboot", NVS_READWRITE, &h) == ESP_OK) { nvs_set_i32(h, "stage", stage); nvs_commit(h); nvs_close(h); }
    /* r4.3.1：每个阶段都打内部 RAM 余量（总空闲 / 最大连续块 / 可 DMA 空闲）与 PSRAM 空闲——运行时预算靠它回传，静态余量说明不了问题 */
    ESP_LOGI(TAG, "启动阶段 %d %s · 内部 %u B（最大块 %u，DMA %u，最低 %u）· PSRAM %u KB", stage, boot_stage_name(stage),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}
/* 在 NVS 初始化之后、其他外设之前调用一次 */
void hal_boot_begin(void)
{
    int32_t prev = 0, streak = 0;
    nvs_handle_t h;
    if (nvs_open("kobiboot", NVS_READWRITE, &h) == ESP_OK) { nvs_get_i32(h, "stage", &prev); nvs_get_i32(h, "streak", &streak); nvs_close(h); }
    if (s_stage_magic == 0x4B4F4249 && s_stage_rtc > 0) prev = s_stage_rtc;
    esp_reset_reason_t rr = esp_reset_reason();
    bool abnormal = rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT || rr == ESP_RST_BROWNOUT;
    boot_rec_t b = {0}; b.crash_streak = streak;
    boot_rec_update(&b, prev, abnormal);
    s_boot.last_stage = prev; s_boot.reset_reason = rr; s_boot.crash_streak = b.crash_streak; s_boot.safe_mode = b.safe_mode;
    s_boot.coredump = esp_core_dump_image_check() == ESP_OK;
    if (nvs_open("kobiboot", NVS_READWRITE, &h) == ESP_OK) { nvs_set_i32(h, "streak", b.crash_streak); nvs_set_i32(h, "lastrr", rr); nvs_commit(h); nvs_close(h); }
    ESP_LOGW(TAG, "上次启动停在「%s」，复位原因 %d，连续异常 %d 次%s", boot_stage_name(prev), rr, b.crash_streak, b.safe_mode ? "，进入安全模式" : "");
    hal_boot_stage(BS_START);
}
bool hal_boot_safe_mode(void) { return s_boot.safe_mode; }
/* 运行稳定后清零连续异常（OTA 健康检查同时确认新版本） */
void hal_boot_healthy(void)
{
    nvs_handle_t h;
    if (nvs_open("kobiboot", NVS_READWRITE, &h) == ESP_OK) { nvs_set_i32(h, "streak", 0); nvs_commit(h); nvs_close(h); }
    s_boot.crash_streak = 0;
}
void hal_heap_info(uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
    if (a) *a = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (b) *b = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    if (c) *c = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    if (d) *d = heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM);
}
void hal_boot_info(hal_bootinfo_t *o)
{
    *o = s_boot;
    o->heap_min_int = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    o->heap_min_psram = heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM);
    o->largest_int = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
}
const char *hal_reset_reason_text(int r)
{
    switch (r) {
    case ESP_RST_POWERON: return "上电";
    case ESP_RST_SW: return "软件重启";
    case ESP_RST_PANIC: return "异常崩溃";
    case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: return "看门狗";
    case ESP_RST_BROWNOUT: return "电压过低";
    case ESP_RST_DEEPSLEEP: return "深睡唤醒";
    case ESP_RST_EXT: return "外部复位";
    case ESP_RST_USB: return "USB 复位";
    default: return "未知";
    }
}
bool hal_coredump_export(const char *path)
{
    size_t addr = 0, size = 0;
    if (esp_core_dump_image_get(&addr, &size) != ESP_OK || !size) return false;
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, NULL);
    if (!p) return false;
    FILE *f = fopen(path, "wb"); if (!f) return false;
    uint8_t *buf = (uint8_t *)malloc(4096); bool ok = buf != NULL;
    for (size_t o = 0; ok && o < size; o += 4096) {
        size_t n = size - o < 4096 ? size - o : 4096;
        ok = esp_partition_read(p, addr - p->address + o, buf, n) == ESP_OK && fwrite(buf, 1, n, f) == n;
    }
    free(buf); fclose(f);
    (void)ok;   /* r4.3：导出到 SD 不再自动擦除（App 上交后用 DELETE /coredump 擦除） */
    return ok;
}

/* r4.3：崩溃转储回传（docs/DESIGN-r4.3 §6）。摘要来自 esp_core_dump_get_summary：RISC-V 上设备端没有完整回溯，只给 PC 与 RA */
#include "kr43.h"
#include "kobi_r3.h"
#include "cJSON.h"
#include "esp_app_desc.h"
static int cd_state(size_t *size)
{
    size_t addr = 0, sz = 0; esp_err_t e = esp_core_dump_image_get(&addr, &sz);
    if (size) *size = e == ESP_OK ? sz : 0;
    if (e == ESP_ERR_NOT_FOUND || (e == ESP_OK && !sz)) return 0;      /* none */
    if (e == ESP_ERR_INVALID_SIZE) return 2;                            /* overflow：分区写不下 */
    if (e != ESP_OK || esp_core_dump_image_check() != ESP_OK) return 3; /* corrupt */
    return 1;
}
bool hal_coredump_raw(uint8_t **b, size_t *n)
{
    *b = NULL; *n = 0;
    size_t addr = 0, size = 0;
    if (cd_state(NULL) != 1 || esp_core_dump_image_get(&addr, &size) != ESP_OK || !size || size > 0x10000) return false;
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, NULL);
    if (!p) return false;
    uint8_t *buf = heap_caps_malloc(size, MALLOC_CAP_SPIRAM); if (!buf) return false;
    if (esp_partition_read(p, addr - p->address, buf, size) != ESP_OK) { free(buf); return false; }
    *b = buf; *n = size; return true;
}
void hal_coredump_erase(void) { esp_core_dump_image_erase(); s_boot.coredump = false; }
void hal_coredump_info(void *obj)
{
    cJSON *o = (cJSON *)obj; size_t size = 0; int st = cd_state(&size);
    static const char *const SN[] = {"none", "ok", "overflow", "corrupt"};
    cJSON_AddBoolToObject(o, "present", st != 0);
    if (!st) { cJSON_AddStringToObject(o, "state", "none"); return; }
    cJSON_AddStringToObject(o, "reason", hal_reset_reason_text(s_boot.reset_reason));
    cJSON_AddStringToObject(o, "state", SN[st]); cJSON_AddNumberToObject(o, "size", (double)size);
    int32_t at = 0; nvs_handle_t h;
    if (nvs_open("kobiboot", NVS_READWRITE, &h) == ESP_OK) {   /* 第一次发现这份转储的时刻（崩溃本身没有时间戳） */
        if (nvs_get_i32(h, "cd_at", &at) != ESP_OK || !at) { time_t now = time(NULL); if (now > 1700000000) { at = (int32_t)now; nvs_set_i32(h, "cd_at", at); nvs_commit(h); } }
        nvs_close(h);
    }
    if (at) cJSON_AddNumberToObject(o, "at", at); else cJSON_AddNullToObject(o, "at");
    esp_core_dump_summary_t *s = heap_caps_calloc(1, sizeof *s, MALLOC_CAP_SPIRAM);
    if (s && st == 1 && esp_core_dump_get_summary(s) == ESP_OK) {
        kcrash_sum_t k; memset(&k, 0, sizeof k);
        memcpy(k.task, s->exc_task, sizeof k.task); k.pc = s->exc_pc; k.cause = s->ex_info.mcause;
        k.bt[0] = s->exc_pc; k.bt[1] = s->ex_info.ra; k.nbt = 2;
        char *j = kcrash_summary_json(&k); cJSON *sj = j ? cJSON_Parse(j) : NULL; free(j);
        if (sj) { cJSON_DeleteItemFromObject(sj, "elfSha256"); cJSON_AddNumberToObject(sj, "mtval", s->ex_info.mtval); cJSON_AddItemToObject(o, "summary", sj); }
        char es[APP_ELF_SHA256_SZ + 1]; memcpy(es, s->app_elf_sha256, APP_ELF_SHA256_SZ); es[APP_ELF_SHA256_SZ] = 0;
        cJSON_AddStringToObject(o, "elfSha256", es);
        char mine[APP_ELF_SHA256_SZ + 1]; esp_app_get_elf_sha256(mine, sizeof mine);
        cJSON_AddStringToObject(o, "fw", !strncmp(mine, es, strlen(es)) ? KOBI_FW_VERSION : "unknown");   /* 崩溃的是不是当前版本 */
    } else cJSON_AddNullToObject(o, "summary");
    free(s);
}

/* ================= 显示 / 声音 ================= */
/* r4.3.1 卡顿根因之一：r3 起开着动态调频（240/80 MHz），但没有任何地方持有 CPU_FREQ_MAX 锁，
 * LVGL 绘制与 Kobi 光栅化大部分时间跑在 80 MHz。现在：屏幕亮着（背光 > 0）就持有 CPU 满频锁，熄屏（背光 0）释放，省电逻辑不变。 */
static esp_pm_lock_handle_t s_ui_lock; static bool s_ui_lock_on;
void hal_ui_boost(bool on)
{
#if CONFIG_PM_ENABLE
    if (!s_ui_lock && esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "kobi_ui", &s_ui_lock) != ESP_OK) return;
    if (on == s_ui_lock_on) return;
    if ((on ? esp_pm_lock_acquire(s_ui_lock) : esp_pm_lock_release(s_ui_lock)) == ESP_OK) s_ui_lock_on = on;
#else
    (void)on;
#endif
}
void hal_backlight_set(int p) { p = p < 0 ? 0 : p > 100 ? 100 : p; hal_ui_boost(p > 0); bsp_display_brightness_set(p); }
uint32_t hal_cpu_mhz(void) { return (uint32_t)(esp_clk_cpu_freq() / 1000000); }
void hal_perf_line(const char *s) { ESP_LOGI("perf", "%s", s); }
static esp_codec_dev_handle_t s_codec;
SemaphoreHandle_t g_audio_mx;
static int s_vol = 60;
static bool s_codec_open;
bool hal_audio_open(void)
{
    if (!s_codec) s_codec = bsp_audio_codec_speaker_init();
    if (!s_codec) return false;
    if (s_codec_open) return true;
    esp_codec_dev_sample_info_t fs = {.bits_per_sample = 16, .channel = 2, .sample_rate = SR};
    if (esp_codec_dev_open(s_codec, &fs) != ESP_CODEC_DEV_OK) return false;
    esp_codec_dev_set_in_gain(s_codec, 30.0f);
    esp_codec_dev_set_out_vol(s_codec, s_vol);
    s_codec_open = true;
    return true;
}
void hal_volume_set(int p) { s_vol = p; if (s_codec && s_codec_open) esp_codec_dev_set_out_vol(s_codec, p); }
/* The board uses two I2S slots. The service and recorder are mono.
 * Keep codec format fixed, feed identical audio into both slots, and
 * select the ES8311 left ADC slot on capture. No per-utterance buffer. */
static bool audio_write(const int16_t *src,size_t n)
{
    int16_t frame[2*120];
    while (n) {
        size_t k=n>120?120:n;
        for (size_t i=0;i<k;i++) frame[2*i]=frame[2*i+1]=src[i];
        if (esp_codec_dev_write(s_codec,frame,k*4)!=ESP_CODEC_DEV_OK) return false;
        src+=k; n-=k;
    }
    return true;
}
static bool audio_read(int16_t *dst,size_t n)
{
    int16_t frame[2*120];
    while (n) {
        size_t k=n>120?120:n;
        if (esp_codec_dev_read(s_codec,frame,k*4)!=ESP_CODEC_DEV_OK) return false;
        for (size_t i=0;i<k;i++) dst[i]=frame[2*i];
        dst+=k; n-=k;
    }
    return true;
}
void hal_play_pcm(const int16_t *pcm, size_t samples) { if(!audio_write(pcm,samples)) ESP_LOGE(TAG,"PCM write failed"); }
/* 13：提示音补播 —— 音频被录音或朗读占用时，在 8 秒内每 300 ms 重试一次，不再直接丢弃 */
static volatile int s_beep_pending;
static void beep_task(void *arg)
{
    (void)arg;
    snd_retry_t sr; snd_request(&sr, (uint32_t)(esp_timer_get_time() / 1000), 8000);
    while (snd_tick(&sr, (uint32_t)(esp_timer_get_time() / 1000))) {
        bool played = false;
        if (xSemaphoreTake(g_audio_mx, pdMS_TO_TICKS(50)) == pdTRUE) {
            if (hal_audio_open()) {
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
                    hal_play_pcm(b, n); free(b); played = true;
                }
                vTaskDelay(pdMS_TO_TICKS(60));
                bsp_board_pa_set(false);
            }
            xSemaphoreGive(g_audio_mx);
        }
        snd_result(&sr, played);
        if (!played) vTaskDelay(pdMS_TO_TICKS(300));
    }
    s_beep_pending = 0;
    vTaskDelete(NULL);
}
void hal_beep(void) { if (s_beep_pending) return; s_beep_pending = 1; if (xTaskCreate(beep_task, "beep", 4096, NULL, 4, NULL) != pdPASS) s_beep_pending = 0; }

/* ================= 录音 ================= */
#include <stdatomic.h>
/* BUSY owns the only PCM buffer. A cancelled worker frees it after its
 * final codec read, even if the UI has already left the recording page. */
enum { REC_IDLE, REC_BUSY, REC_DONE, REC_ABANDONED };
static atomic_int rec_state;
static uint8_t *s_wav;
static size_t g_rec_n;
static void rec_discard(void)
{
    free(s_wav); s_wav = NULL; g_rec_n = 0;
    atomic_store(&rec_state, REC_IDLE);
}
static atomic_bool s_recording, s_rec_limit; static volatile float s_level, s_peak;
static void rec_task(void *p)
{
    (void)p;
    int16_t buf[480];
    while (s_recording) {
        if (!audio_read(buf,480)) { vTaskDelay(1); continue; }
        double e = 0; int pk = 0;
        for (int i = 0; i < 480; i++) { e += (double)buf[i] * buf[i]; int a = abs(buf[i]); if (a > pk) pk = a; }
        s_level = fminf(1.f, sqrtf((float)(e / 480)) / 6000.f);
        if (pk / 32768.f > s_peak) s_peak = pk / 32768.f;
        size_t room = SR * REC_MAX_S - g_rec_n;
        size_t k = room < 480 ? room : 480;
        memcpy(s_wav + 44 + g_rec_n * 2, buf, k * 2); g_rec_n += k;
        if (room <= 480) { s_rec_limit = true; break; }   /* 15 秒上限：立即结束 */
    }
    s_recording = false;
    int expected = REC_BUSY;
    if (!atomic_compare_exchange_strong(&rec_state, &expected, REC_DONE)) rec_discard();
    xSemaphoreGive(g_audio_mx);
    vTaskDelete(NULL);
}
/* r4.3.2：麦克风最近一次启动结果（区分「被占用」「音频芯片初始化失败」「内存不足」，提示文案与 /voice/status 用） */
static volatile int s_mic_st;   /* HAL_MIC_* */
int hal_mic_state(void) { return s_mic_st; }
bool hal_rec_start(void)
{
    if (s_recording) { s_mic_st = HAL_MIC_BUSY; return false; }   /* r3：上一段还没结束，视为启动失败（不会误发旧录音） */
    if (xSemaphoreTake(g_audio_mx, pdMS_TO_TICKS(200)) != pdTRUE) { s_mic_st = HAL_MIC_BUSY; ESP_LOGW(TAG, "录音启动失败：音频被占用（语音对话 / 唤醒词 / 播放）"); return false; }
    if (!hal_audio_open()) { xSemaphoreGive(g_audio_mx); s_mic_st = HAL_MIC_CODEC; ESP_LOGE(TAG, "录音启动失败：ES8311 编解码器打开失败（codec=%p）", (void *)s_codec); return false; }
    rec_discard();
    s_wav = heap_caps_malloc(44 + SR * REC_MAX_S * 2, MALLOC_CAP_SPIRAM);
    if (!s_wav) { xSemaphoreGive(g_audio_mx); s_mic_st = HAL_MIC_NOMEM; ESP_LOGE(TAG, "录音启动失败：PSRAM 不足（%u B）", (unsigned)(44 + SR * REC_MAX_S * 2)); return false; }
    atomic_store(&rec_state, REC_BUSY); s_peak = 0; s_rec_limit = false; s_recording = true;
    if (xTaskCreate(rec_task, "rec", 4096, NULL, 6, NULL) != pdPASS) { s_recording = false; rec_discard(); xSemaphoreGive(g_audio_mx); s_mic_st = HAL_MIC_NOMEM; ESP_LOGE(TAG, "录音启动失败：任务栈内存不足"); return false; }
    s_mic_st = HAL_MIC_OK;
    return true;
}
void hal_rec_cancel(void)
{
    s_recording = false;
    int expected = REC_BUSY;
    if (!atomic_compare_exchange_strong(&rec_state, &expected, REC_ABANDONED) && expected == REC_DONE)
        rec_discard();
}
void hal_rec_stop(void)
{
    s_recording = false;
    TickType_t start = xTaskGetTickCount();
    while (atomic_load(&rec_state) == REC_BUSY) {
        if (xTaskGetTickCount() - start >= pdMS_TO_TICKS(80)) { hal_rec_cancel(); break; }
        vTaskDelay(1);
    }
}
float hal_rec_level(void) { return s_level; }
float hal_rec_peak(void) { return s_peak; }
bool hal_rec_limit_hit(void) { return s_rec_limit; }
void hal_wav_header(uint8_t *h, uint32_t bytes)
{
    uint32_t sr = SR, br = SR * 2;
    memcpy(h, "RIFF", 4); uint32_t v = 36 + bytes; memcpy(h + 4, &v, 4); memcpy(h + 8, "WAVEfmt ", 8);
    v = 16; memcpy(h + 16, &v, 4); uint16_t s = 1; memcpy(h + 20, &s, 2); memcpy(h + 22, &s, 2);
    memcpy(h + 24, &sr, 4); memcpy(h + 28, &br, 4); s = 2; memcpy(h + 32, &s, 2); s = 16; memcpy(h + 34, &s, 2);
    memcpy(h + 36, "data", 4); memcpy(h + 40, &bytes, 4);
}
uint8_t *hal_rec_take_wav(uint32_t *len)
{
    if (atomic_load(&rec_state) != REC_DONE) return NULL;
    if (!g_rec_n) { rec_discard(); return NULL; }
    *len = 44 + g_rec_n * 2;
    uint8_t *wav = s_wav;
    s_wav = NULL;
    rec_discard();
    hal_wav_header(wav, *len - 44);
    return wav;
}
bool hal_rec_save_wav(const char *path, int *ms)
{
    uint32_t len;
    uint8_t *wav = hal_rec_take_wav(&len);
    if (!wav) return false;
    bool ok = kfs_write(path, wav, len) == KFS_OK;
    if (ms) *ms = (int)((len - 44) * 500 / SR);
    free(wav);
    return ok;
}
typedef struct { char path[128]; hal_result_cb_t cb; void *ud; bool ok; } play_job_t;
static void play_ui(void *p) { play_job_t *j = (play_job_t *)p; if (j->cb) j->cb(j->ok, j->ok ? "" : "无法播放", j->ud); free(j); }
static void play_task(void *p)
{
    play_job_t *j = (play_job_t *)p;
    FILE *f = fopen(j->path, "rb");
    if (f && xSemaphoreTake(g_audio_mx, pdMS_TO_TICKS(2000)) == pdTRUE) {
        if (fseek(f, 44, SEEK_SET) == 0 && hal_audio_open()) {
            int16_t *b = malloc(4096);
            if (b) {
                size_t n;
                bool wrote = false, ok = true;
                bsp_board_pa_set(true);
                while ((n = fread(b, 1, 4096, f)) > 0) {
                    if ((n & 1) || !audio_write(b, n / 2)) { ok = false; break; }
                    wrote = true;
                }
                j->ok = wrote && ok && !ferror(f);
                free(b);
                vTaskDelay(pdMS_TO_TICKS(60));
                bsp_board_pa_set(false);
            }
        }
        xSemaphoreGive(g_audio_mx);
    }
    if (f) fclose(f);
    if (!hal_ui_post(play_ui, j)) free(j);
    vTaskDelete(NULL);
}
void hal_play_wav_async(const char *path, hal_result_cb_t cb, void *ud)
{
    play_job_t *j = (play_job_t *)calloc(1, sizeof *j);
    if (!j) { if (cb) cb(false, "内存不足", ud); return; }
    snprintf(j->path, sizeof j->path, "%s", path); j->cb = cb; j->ud = ud;
    if (xTaskCreate(play_task, "play", 4096, j, 5, NULL) != pdPASS) play_ui(j);
}

/* ================= 时间：SNTP 校时写入 PCF85063，断网用 RTC ================= */
static atomic_int s_tsrc;
extern void kapi_time_changed(const char *source);
static void ntp_evt(void *p) { (void)p; kapi_time_changed("ntp"); }
static int rtc_basis_read(void)
{
    int32_t format;
    if (!nvs_ok()) return RTC_FMT_PENDING;
    esp_err_t err = nvs_get_i32(s_nvs, "rtc_utc", &format);
    if (err == ESP_ERR_NVS_NOT_FOUND) return RTC_FMT_LEGACY_LOCAL;
    return err == ESP_OK ? format : RTC_FMT_PENDING;
}
static bool rtc_basis_write(int format, void *ctx)
{
    (void)ctx;
    return nvs_ok() && nvs_set_i32(s_nvs, "rtc_utc", format) == ESP_OK && nvs_commit(s_nvs) == ESP_OK;
}
static bool rtc_utc_write(int64_t epoch, void *ctx)
{
    (void)ctx;
    time_t now = (time_t)epoch; struct tm tm;
    if (!gmtime_r(&now, &tm) || tm.tm_year < 124 || tm.tm_year > 169) return false;
    bsp_sensor_datetime_t d = {(uint16_t)(tm.tm_year + 1900), (uint8_t)(tm.tm_mon + 1), (uint8_t)tm.tm_mday, (uint8_t)tm.tm_hour, (uint8_t)tm.tm_min, (uint8_t)tm.tm_sec, (uint8_t)tm.tm_wday};
    return bsp_rtc_set_datetime(&d) == ESP_OK;
}
static bool rtc_store_sync(int64_t epoch)
{
    if (rtc_basis_read() == RTC_FMT_UTC)
        return rtc_utc_write(epoch, NULL);
    return rtc_basis_write(RTC_FMT_PENDING, NULL) && rtc_utc_write(epoch, NULL) &&
           rtc_basis_write(RTC_FMT_UTC, NULL);
}
static void sntp_cb(struct timeval *tv)
{
    (void)tv;
    bool first = atomic_exchange(&s_tsrc, 2) != 2;
    if (first) hal_ui_post(ntp_evt, NULL);   /* r4.3.2：time.changed（只在本次开机第一次同步时推） */
    if (rtc_store_sync((int64_t)time(NULL))) ESP_LOGI(TAG, "SNTP 校时完成并写入 RTC（UTC）");
    else ESP_LOGW(TAG, "SNTP 校时完成，但无法保存到 RTC");
}
void hal_time_set_tz(int minutes)
{
    char tz[24]; int h = minutes / 60, m = abs(minutes % 60);
    if (m) snprintf(tz, sizeof tz, "UTC%c%d:%02d", minutes >= 0 ? '-' : '+', abs(h), m);
    else snprintf(tz, sizeof tz, "UTC%c%d", minutes >= 0 ? '-' : '+', abs(h));
    setenv("TZ", tz, 1); tzset();
}
static void time_init(void)
{
    int32_t tzm = hal_kv_get_i32("tz", 480);
    bsp_sensor_datetime_t d;
    if (bsp_rtc_get_datetime(&d) == ESP_OK) {
        int64_t raw = sch_min(d.year, d.month, d.day, d.hour, d.minute) * 60 + d.second, utc;
        if (rtc_restore_utc(rtc_basis_read(), raw,
                            rtc_basis_write, rtc_utc_write, NULL, &utc)) {
            struct timeval tv = {(time_t)utc, 0};
            if (settimeofday(&tv, NULL) == 0) s_tsrc = 1;
        }
    }
    if (!s_tsrc) ESP_LOGW(TAG, "没有可信的 RTC 时间，等待手机/NTP 校时");
    hal_time_set_tz(tzm);
    /* r4.0：clock.ntp（NVS x_ntp，缺键或越界按默认开）；之后 App 改设置由 hal_time_ntp_enable() 生效 */
    hal_time_ntp_enable(hal_kv_get_i32("x_ntp", 1) != 0);
}
static bool s_ntp_on;
void hal_time_ntp_enable(bool on)
{
    if (on == s_ntp_on) return;
    s_ntp_on = on;
    if (on) {
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "ntp.aliyun.com");
        esp_sntp_setservername(1, "pool.ntp.org");
        sntp_set_time_sync_notification_cb(sntp_cb);
        esp_sntp_init();     /* 重新打开时立即发起一次校时 */
        ESP_LOGI(TAG, "SNTP 自动校时：开");
    } else {
        esp_sntp_stop();     /* 只停自动校时；当前系统时间与 RTC 不变 */
        ESP_LOGI(TAG, "SNTP 自动校时：关（只用 RTC）");
    }
}
bool hal_time_ntp_enabled(void) { return s_ntp_on; }
void hal_time_now(struct tm *out) { time_t t = time(NULL); localtime_r(&t, out); }
int64_t hal_unix_now(void) { return (int64_t)time(NULL); }
bool hal_time_synced(void) { return s_tsrc == 2; }
/* r4.3.2：POST /api/v1/time —— App 用手机时间对时：系统时间 + RTC（UTC） */
bool hal_time_set_unix(int64_t t)
{
    struct timeval tv = {(time_t)t, 0};
    if (settimeofday(&tv, NULL) != 0) return false;
    int was = atomic_load(&s_tsrc);
    while (was != 2 && !atomic_compare_exchange_weak(&s_tsrc, &was, 3)) {}
    if (rtc_store_sync(t)) ESP_LOGI(TAG, "App 对时完成并写入 RTC（UTC）");
    else ESP_LOGW(TAG, "App 对时完成，但无法保存到 RTC");
    return true;
}
int  hal_time_source(void) { return s_tsrc; }
bool hal_rtc_read(struct tm *o)
{
    bsp_sensor_datetime_t d;
    if (rtc_basis_read() != RTC_FMT_UTC) return false;
    if (bsp_rtc_get_datetime(&d) != ESP_OK) return false;
    memset(o, 0, sizeof *o); o->tm_year = d.year - 1900; o->tm_mon = d.month - 1; o->tm_mday = d.day; o->tm_hour = d.hour; o->tm_min = d.minute; o->tm_sec = d.second;
    return d.year >= 2024;
}

/* ================= 传感器 ================= */
/* Only the worker touches SHTC3. UI consumes a coherent snapshot once per sample. */
#include "kenv.h"
typedef struct { float t, h; bool ok; } env_result_t;
static portMUX_TYPE env_lock = portMUX_INITIALIZER_UNLOCKED;
static env_result_t env_pending, env_current;
static bool env_new;
static TaskHandle_t env_task;
static void env_worker(void *arg)
{
    for (;;) {
        env_result_t r = {0};
        r.ok = bsp_environment_get_data(&r.t, &r.h) == ESP_OK;
        portENTER_CRITICAL(&env_lock);
        env_pending = r;
        env_new = true;
        portEXIT_CRITICAL(&env_lock);
        vTaskDelay(pdMS_TO_TICKS(KENV_SAMPLE_SEC * 1000));
    }
}
bool hal_env_poll(void)
{
    if (!env_task && xTaskCreate(env_worker, "env", 3072, NULL, 2, &env_task) != pdPASS) {
        env_task = NULL;
        env_current.ok = false;
        return true;
    }
    portENTER_CRITICAL(&env_lock);
    bool fresh = env_new;
    if (fresh) { env_current = env_pending; env_new = false; }
    portEXIT_CRITICAL(&env_lock);
    return fresh;
}
bool hal_env_read(float *t, float *h)
{
    if (!env_current.ok) return false;
    *t = env_current.t; *h = env_current.h;
    return true;
}
bool hal_imu_read(float *ax, float *ay, float *az)
{
    return bsp_imu_get_accel(ax, ay, az) == ESP_OK;
}

/* Game I2C/recovery stays on a worker. Old snapshots from prior page sessions
 * are never published; a brief failed read does not overwrite a recent sample. */
static portMUX_TYPE maze_imu_lock = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t maze_imu_task;
static bool maze_imu_enabled;
static unsigned maze_imu_epoch;
static struct {
    float x, y, z;
    int64_t ts;
    uint32_t seq;
    hal_imu_state_t state;
} maze_sample;

static void maze_imu_run(void *unused)
{
    (void)unused;
    unsigned prev_epoch = 0, failed = 0;
    bool init = true, recover = false;
    for (;;) {
        portENTER_CRITICAL(&maze_imu_lock);
        bool on = maze_imu_enabled;
        unsigned epoch = maze_imu_epoch;
        portEXIT_CRITICAL(&maze_imu_lock);
        if (!on) { ulTaskNotifyTake(pdTRUE, portMAX_DELAY); continue; }
        if (epoch != prev_epoch) {
            prev_epoch = epoch; failed = 0; init = true; recover = false;
        }
        esp_err_t st = ESP_OK;
        bool probing = init;
        if (probing) st = recover ? bsp_imu_recover() : bsp_imu_init();
        if (st == ESP_OK) init = false;
        float x = 0, y = 0, z = 0;
        bool sampling = st == ESP_OK;
        if (sampling) st = bsp_imu_get_accel(&x, &y, &z);
        bool ok = st == ESP_OK && (x != 0.f || y != 0.f || z != 0.f);
        hal_imu_state_t state = ok ? HAL_IMU_READY
            : (!sampling && st == ESP_ERR_NOT_FOUND ? HAL_IMU_MISSING : HAL_IMU_RETRY);
        unsigned delay = 25;
        if (ok) failed = 0;
        else if (!sampling) delay = state == HAL_IMU_MISSING ? 1200 : 450;
        else if (++failed >= 4) { failed = 0; init = recover = true; delay = 180; }
        else delay = 45;
        int64_t now = esp_timer_get_time();
        portENTER_CRITICAL(&maze_imu_lock);
        if (maze_imu_enabled && epoch == maze_imu_epoch) {
            maze_sample.state = state;
            if (ok) {
                maze_sample.x = x; maze_sample.y = y; maze_sample.z = z;
                maze_sample.ts = now; ++maze_sample.seq;
            } else if (state == HAL_IMU_MISSING) maze_sample.ts = 0;
        }
        portEXIT_CRITICAL(&maze_imu_lock);
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(delay));
    }
}

void hal_imu_stream_set(bool on)
{
    if (on && hal_boot_safe_mode()) {
        portENTER_CRITICAL(&maze_imu_lock);
        maze_sample.state = HAL_IMU_DISABLED;
        portEXIT_CRITICAL(&maze_imu_lock);
        return;
    }
    if (on && !maze_imu_task &&
        xTaskCreate(maze_imu_run, "maze_imu", 4096, NULL, 2, &maze_imu_task) != pdPASS) {
        portENTER_CRITICAL(&maze_imu_lock);
        maze_sample.state = HAL_IMU_RESOURCE;
        portEXIT_CRITICAL(&maze_imu_lock);
        return;
    }
    if (!maze_imu_task) return;
    portENTER_CRITICAL(&maze_imu_lock);
    if (maze_imu_enabled != on) {
        maze_imu_enabled = on; ++maze_imu_epoch; maze_sample.ts = 0;
        maze_sample.state = HAL_IMU_STARTING;
    }
    portEXIT_CRITICAL(&maze_imu_lock);
    xTaskNotifyGive(maze_imu_task);
}

hal_imu_state_t hal_imu_stream_latest(float *x, float *y, float *z, uint32_t *seq)
{
    int64_t ts;
    hal_imu_state_t state;
    portENTER_CRITICAL(&maze_imu_lock);
    ts = maze_sample.ts; state = maze_sample.state;
    *x = maze_sample.x; *y = maze_sample.y; *z = maze_sample.z; *seq = maze_sample.seq;
    portEXIT_CRITICAL(&maze_imu_lock);
    if (ts > 0 && esp_timer_get_time() - ts <= 100000) return HAL_IMU_READY;
    return state == HAL_IMU_READY ? HAL_IMU_RETRY : state;
}

bool hal_battery_voltage(float *v) { uint16_t raw; return bsp_battery_get_voltage(v, &raw) == ESP_OK; }

/* ================= BLE（NimBLE，r3：绑定持久化到 NVS、关闭时停主机、扫描不阻塞 UI） ================= */
static volatile bool s_ble_on, s_ble_inited, s_ble_synced;
static hal_ble_dev_t s_bdev[24]; static int s_nb;
static hal_ble_cb_t s_bcb; static void *s_bud;
static SemaphoreHandle_t s_bmx;
static int s_scan_pending;   /* 主机未同步时先登记，同步回调里再开始 */
typedef struct { hal_ble_dev_t d[24]; int n; bool done; hal_ble_cb_t cb; void *ud; } ble_post_t;
static void ble_ui(void *p) { ble_post_t *b = (ble_post_t *)p; if (b->cb) b->cb(b->d, b->n, b->done, b->ud); free(b); }
static void ble_report(bool done)
{
    ble_post_t *b = (ble_post_t *)malloc(sizeof(ble_post_t)); if (!b) return;
    xSemaphoreTake(s_bmx, portMAX_DELAY);
    memcpy(b->d, s_bdev, sizeof s_bdev); b->n = s_nb;
    xSemaphoreGive(s_bmx);
    b->done = done; b->cb = s_bcb; b->ud = s_bud;
    if (!hal_ui_post(ble_ui, b)) free(b);
}
static int gap_ev(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    if (ev->type == BLE_GAP_EVENT_DISC) {
        struct ble_hs_adv_fields f;
        char name[32] = {0};
        if (ble_hs_adv_parse_fields(&f, ev->disc.data, ev->disc.length_data) == 0 && f.name && f.name_len) { int n = f.name_len < 31 ? f.name_len : 31; memcpy(name, f.name, n); }
        char addr[18]; const uint8_t *a = ev->disc.addr.val;
        snprintf(addr, sizeof addr, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
        xSemaphoreTake(s_bmx, portMAX_DELAY);
        int k; for (k = 0; k < s_nb; k++) if (!strcmp(s_bdev[k].addr, addr)) break;
        if (k == s_nb && s_nb < 24) { s_nb++; memset(&s_bdev[k], 0, sizeof s_bdev[k]); snprintf(s_bdev[k].addr, 18, "%s", addr); }
        if (k < 24) { s_bdev[k].rssi = ev->disc.rssi; s_bdev[k].addr_type = ev->disc.addr.type; if (name[0]) snprintf(s_bdev[k].name, 32, "%s", name); }
        xSemaphoreGive(s_bmx);
        static uint32_t last; uint32_t now = xTaskGetTickCount();
        if (now - last > pdMS_TO_TICKS(700)) { last = now; ble_report(false); }
    } else if (ev->type == BLE_GAP_EVENT_DISC_COMPLETE) ble_report(true);
    return 0;
}
static void scan_go(int seconds)
{
    struct ble_gap_disc_params dp = {0};
    dp.passive = 0; dp.filter_duplicates = 0; dp.itvl = 0x50; dp.window = 0x30;
    uint8_t own; ble_hs_id_infer_auto(0, &own);
    ble_gap_disc_cancel();
    if (ble_gap_disc(own, seconds * 1000, &dp, gap_ev, NULL) != 0) ble_report(true);
}
static void ble_sync(void) { s_ble_synced = true; if (s_scan_pending) { int s = s_scan_pending; s_scan_pending = 0; scan_go(s); } }
static void ble_reset(int r) { (void)r; s_ble_synced = false; }
static void ble_host_task(void *p) { (void)p; nimble_port_run(); nimble_port_freertos_deinit(); }
static void ble_up(void)
{
    if (s_ble_inited) return;
    if (nimble_port_init() != ESP_OK) { ESP_LOGW(TAG, "NimBLE 初始化失败"); return; }
    ble_hs_cfg.sync_cb = ble_sync; ble_hs_cfg.reset_cb = ble_reset;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_YESNO;
    ble_hs_cfg.sm_bonding = 1; ble_hs_cfg.sm_mitm = 1; ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_store_config_init();   /* r3：CONFIG_BT_NIMBLE_NVS_PERSIST=y，绑定写入 NVS，重启后仍在 */
    nimble_port_freertos_init(ble_host_task);
    s_ble_inited = true;
}
static void ble_down(void)
{
    if (!s_ble_inited) return;
    if (s_ble_synced) { ble_gap_disc_cancel(); ble_gap_conn_cancel(); }
    if (nimble_port_stop() == 0) nimble_port_deinit();   /* 14：关闭蓝牙时停主机与控制器（功耗待板测） */
    s_ble_inited = false; s_ble_synced = false;
}
void hal_ble_enable(bool on) { s_ble_on = on; if (on) ble_up(); else ble_down(); }
bool hal_ble_enabled(void) { return s_ble_on; }
void hal_ble_scan_async(int seconds, hal_ble_cb_t cb, void *ud)
{
    if (!s_ble_on) hal_ble_enable(true);
    s_bcb = cb; s_bud = ud; s_nb = 0;
    if (!s_ble_inited) { ble_report(true); return; }
    if (!s_ble_synced) { s_scan_pending = seconds; return; }   /* 不在 UI 线程等待同步 */
    scan_go(seconds);
}
int hal_ble_bonded(char (*addrs)[18], int max)
{
    if (!s_ble_inited || !s_ble_synced) return -1;
    ble_addr_t a[8]; int n = 0;
    if (ble_store_util_bonded_peers(a, &n, 8) != 0) return -1;
    int k = 0;
    for (int i = 0; i < n && k < max; i++) { const uint8_t *v = a[i].val; snprintf(addrs[k++], 18, "%02X:%02X:%02X:%02X:%02X:%02X", v[5], v[4], v[3], v[2], v[1], v[0]); }
    return k;
}

/* ---- 配对：单一终态（bp_t），结果快照，数字比较确认超时 30 秒 ---- */
typedef struct { hal_passkey_cb_t pk; hal_result_cb_t cb; void *ud; uint16_t conn; uint32_t code; bp_t bp; } pair_t;
static pair_t s_pair;
static esp_timer_handle_t s_pair_tmr;
typedef struct { hal_result_cb_t cb; void *ud; bool ok; char msg[48]; } pair_res_t;
static void pair_res_ui(void *p) { pair_res_t *r = (pair_res_t *)p; if (r->cb) r->cb(r->ok, r->msg, r->ud); free(r); }
static void pair_ev_final(bp_ev_t ev)
{
    if (!bp_event(&s_pair.bp, ev)) return;   /* 已有终态：忽略后续事件 */
    if (s_pair_tmr) esp_timer_stop(s_pair_tmr);
    pair_res_t *r = (pair_res_t *)calloc(1, sizeof *r);
    if (r) { r->cb = s_pair.cb; r->ud = s_pair.ud; r->ok = s_pair.bp.ok; snprintf(r->msg, sizeof r->msg, "%s", s_pair.bp.msg); if (!hal_ui_post(pair_res_ui, r)) free(r); }
    s_pair.bp.active = false;
}
static void pair_timeout(void *a) { (void)a; if (s_pair.bp.active) { ble_gap_terminate(s_pair.conn, BLE_ERR_REM_USER_CONN_TERM); pair_ev_final(BP_EV_TIMEOUT); } }
static bool parse_addr(const char *s, uint8_t type, ble_addr_t *a)
{
    unsigned v[6];
    if (sscanf(s, "%x:%x:%x:%x:%x:%x", &v[5], &v[4], &v[3], &v[2], &v[1], &v[0]) != 6) return false;
    a->type = type; for (int i = 0; i < 6; i++) a->val[i] = (uint8_t)v[i];
    return true;
}
typedef struct { hal_passkey_cb_t pk; uint32_t code; void *ud; } pk_post_t;
static void pk_ui(void *p) { pk_post_t *x = (pk_post_t *)p; if (x->pk) x->pk(x->code, x->ud); else hal_ble_passkey_reply(true); free(x); }
static void post_pk(void)
{
    pk_post_t *x = (pk_post_t *)malloc(sizeof *x); if (!x) return;
    x->pk = s_pair.pk; x->code = s_pair.code; x->ud = s_pair.ud; if (!hal_ui_post(pk_ui, x)) free(x);
    esp_timer_start_once(s_pair_tmr, 30 * 1000000ULL);
}
static int pair_ev(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status) { pair_ev_final(BP_EV_CONN_FAIL); break; }
        s_pair.conn = ev->connect.conn_handle;
        if (ble_gap_security_initiate(s_pair.conn) != 0) { ble_gap_terminate(s_pair.conn, BLE_ERR_REM_USER_CONN_TERM); pair_ev_final(BP_EV_ENC_FAIL); }
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        pair_ev_final(ev->enc_change.status == 0 ? BP_EV_ENC_OK : BP_EV_ENC_FAIL);
        ble_gap_terminate(ev->enc_change.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        break;
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        if (ev->passkey.params.action == BLE_SM_IOACT_NUMCMP) { s_pair.code = ev->passkey.params.numcmp; post_pk(); }
        else if (ev->passkey.params.action == BLE_SM_IOACT_DISP) {
            struct ble_sm_io io = {.action = BLE_SM_IOACT_DISP, .passkey = (uint32_t)(esp_random() % 1000000)};
            s_pair.code = io.passkey; ble_sm_inject_io(s_pair.conn, &io); post_pk();
        }
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        struct ble_gap_conn_desc d;
        if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &d) == 0) ble_store_util_delete_peer(&d.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    case BLE_GAP_EVENT_DISCONNECT: pair_ev_final(BP_EV_DISCONNECT); break;
    default: break;
    }
    return 0;
}
void hal_ble_passkey_reply(bool accept)
{
    if (!s_pair.bp.active) return;
    if (s_pair_tmr) esp_timer_stop(s_pair_tmr);
    struct ble_sm_io io = {.action = BLE_SM_IOACT_NUMCMP, .numcmp_accept = accept};
    ble_sm_inject_io(s_pair.conn, &io);
    if (!accept) { pair_ev_final(BP_EV_REJECT); ble_gap_terminate(s_pair.conn, BLE_ERR_REM_USER_CONN_TERM); }
}
void hal_ble_pair_async(const char *addr, uint8_t type, hal_passkey_cb_t pk, hal_result_cb_t cb, void *ud)
{
    static uint32_t seq;
    ble_addr_t a;
    if (!s_ble_synced || !parse_addr(addr, type, &a)) { if (cb) cb(false, "蓝牙未就绪", ud); return; }
    if (s_pair.bp.active) { if (cb) cb(false, "正在配对其他设备", ud); return; }
    if (!s_pair_tmr) { esp_timer_create_args_t ta = {.callback = pair_timeout, .name = "pair"}; esp_timer_create(&ta, &s_pair_tmr); }
    memset(&s_pair, 0, sizeof s_pair);
    s_pair.pk = pk; s_pair.cb = cb; s_pair.ud = ud; bp_begin(&s_pair.bp, ++seq);
    ble_gap_disc_cancel();
    uint8_t own; ble_hs_id_infer_auto(0, &own);
    if (ble_gap_connect(own, &a, 10000, NULL, pair_ev, NULL) != 0) { s_pair.bp.active = false; if (cb) cb(false, "无法连接", ud); }
}
void hal_ble_unpair(const char *addr, uint8_t type)
{
    ble_addr_t a;
    if (s_ble_synced && parse_addr(addr, type, &a)) ble_gap_unpair(&a);
}

/* ================= 存储：/data（FAT，r3 不再自动格式化） ================= */
static wl_handle_t s_wl = WL_INVALID_HANDLE;
static bool s_data_ro;
static void data_mount(void)
{
    esp_vfs_fat_mount_config_t mc = {.format_if_mount_failed = false, .max_files = 8, .allocation_unit_size = 4096};
    /* Establish virgin media BEFORE wear-levelling can write its metadata. */
    bool ever = hal_kv_get_i32("fat_ok",0)!=0;
    const esp_partition_t *p=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_DATA_FAT,"storage");
    bool blank=!ever && p && p->size && nvs_ok();
    if (blank) {
        uint32_t w[128];
        for (size_t off=0; blank && off<p->size; off+=sizeof w) {
            if (p->size-off<sizeof w || esp_partition_read(p,off,w,sizeof w)!=ESP_OK) { blank=false; break; }
            for (size_t x=0; x<sizeof w/sizeof *w; x++) if (w[x]!=UINT32_MAX) { blank=false; break; }
            if (!(off%0x40000)) vTaskDelay(1);
        }
    }
    mc.format_if_mount_failed=blank;
    esp_err_t r=esp_vfs_fat_spiflash_mount_rw_wl("/data","storage",&mc,&s_wl);
    fm_decision_t d=fat_mount_decide(r==ESP_OK,ever,false);
    if (d == FM_MOUNTED) { if (!ever) hal_kv_set_i32("fat_ok", 1); s_data_ro = false; kfs_readonly = false; }
    else { s_data_ro = true; kfs_readonly = true; ESP_LOGE(TAG, "数据分区挂载失败（已有数据），不自动格式化，已停写"); }
}
bool hal_data_readonly(void) { return s_data_ro; }
bool hal_data_format(void)
{
    if (s_wl != WL_INVALID_HANDLE) { esp_vfs_fat_spiflash_unmount_rw_wl("/data", s_wl); s_wl = WL_INVALID_HANDLE; }
    esp_vfs_fat_mount_config_t mc = {.format_if_mount_failed = true, .max_files = 8, .allocation_unit_size = 4096};
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "storage");
    if (p) esp_partition_erase_range(p, 0, p->size);
    bool ok = esp_vfs_fat_spiflash_mount_rw_wl("/data", "storage", &mc, &s_wl) == ESP_OK;
    if (ok) { s_data_ro = false; kfs_readonly = false; hal_kv_set_i32("fat_ok", 1); }
    return ok;
}
const char *hal_sd_dir(void) { return bsp_sdcard_acquire() == ESP_OK ? BSP_SD_MOUNT_POINT : NULL; }
void hal_sd_release(void) { bsp_sdcard_release(); }
/* r4.2：res 分区（data, 0x40）整块 mmap 成只读数据，字库就地使用；映射常驻不释放 */
void hal_res_map(const uint8_t **base, size_t *len)
{
    *base = NULL; *len = 0;
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "res");
    if (!p) { ESP_LOGE(TAG, "没有 res 分区（分区表不对，请按 FLASHING.md 用 merged.bin 全新安装）"); return; }
    /* r4.3.1：四线 Flash 的 cache 只能映射 16 MiB 以内（24 位地址）。r4.2/r4.3 的 res 在 0xE20000–0x1420000，跨界 → mmap 必然失败 */
    if (p->address + p->size > 0x1000000) { ESP_LOGE(TAG, "res 分区 0x%lx+0x%lx 超过 16 MiB，无法映射：分区表是旧版，请用 r4.3.2 merged.bin 全新安装", (unsigned long)p->address, (unsigned long)p->size); return; }
    const void *ptr = NULL; esp_partition_mmap_handle_t h;
    esp_err_t r = esp_partition_mmap(p, 0, p->size, ESP_PARTITION_MMAP_DATA, &ptr, &h);
    if (r != ESP_OK) { ESP_LOGE(TAG, "res 分区映射失败 %s", esp_err_to_name(r)); return; }
    *base = (const uint8_t *)ptr; *len = p->size;
    ESP_LOGI(TAG, "res 分区 0x%lx（%lu B）已映射到 %p", (unsigned long)p->address, (unsigned long)p->size, ptr);
}
uint32_t hal_us(void) { return (uint32_t)esp_timer_get_time(); }
void hal_part_info(hal_partinfo_t *o)
{
    memset(o, 0, sizeof *o);
    const esp_partition_t *r = esp_ota_get_running_partition(), *n = esp_ota_get_next_update_partition(NULL);
    if (r) { snprintf(o->running, sizeof o->running, "%s", r->label); o->run_addr = r->address; o->run_size = r->size;
             esp_ota_img_states_t st; static const char *const SN[] = {"new", "pending_verify", "valid", "invalid", "aborted"};
             snprintf(o->state, sizeof o->state, "%s", esp_ota_get_state_partition(r, &st) == ESP_OK ? (st <= ESP_OTA_IMG_ABORTED ? SN[st] : "undefined") : "factory"); }
    if (n) snprintf(o->next, sizeof o->next, "%s", n->label);
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "res");
    if (p) { o->res_addr = p->address; o->res_size = p->size; }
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
const char *hal_data_dir(void) { return "/data"; }

/* ================= 恢复出厂（04） ================= */
static void rm_tree(const char *dir)
{
    DIR *d = opendir(dir); if (!d) return;
    struct dirent *e; char p[300];
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) { rm_tree(p); rmdir(p); } else remove(p);
    }
    closedir(d);
}
bool hal_factory_reset(void)
{
    ESP_LOGW(TAG, "恢复出厂：清 Wi-Fi 驱动凭据、BLE 绑定、NVS、/data");
    esp_wifi_disconnect();
    esp_wifi_restore();                                   /* Wi-Fi 驱动另存的网络 */
    if (s_ble_inited && s_ble_synced) ble_store_clear();  /* BLE 绑定 */
    ble_down();
    if (!s_data_ro) rm_tree("/data");
    int32_t rtc_fmt = rtc_basis_read();
    if (s_nvs) { nvs_close(s_nvs); s_nvs = 0; }
    nvs_flash_deinit();
    esp_err_t r = nvs_flash_erase();                      /* 全部 NVS：设置、NimBLE 绑定、启动记录 */
    nvs_flash_init();
    { nvs_handle_t h2; if (nvs_open("kobi", NVS_READWRITE, &h2) == ESP_OK) { nvs_set_i32(h2, "rtc_utc", rtc_fmt); nvs_commit(h2); nvs_close(h2); } }
    /* 核对：kobi 命名空间应为空，/data 应无文件 */
    nvs_handle_t h; bool clean = r == ESP_OK;
    if (nvs_open("kobi", NVS_READONLY, &h) == ESP_OK) { int32_t v; if (nvs_get_i32(h, "theme", &v) == ESP_OK || nvs_get_i32(h, "fat_ok", &v) == ESP_OK) clean = false; nvs_close(h); }
    wifi_config_t c; if (esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK && c.sta.ssid[0]) clean = false;
    DIR *d = opendir("/data"); if (d) { struct dirent *e; while ((e = readdir(d))) if (e->d_name[0] != '.') { clean = false; break; } closedir(d); }
    ESP_LOGW(TAG, "恢复出厂核对：%s", clean ? "通过" : "未通过");
    /* r4.1：重置记录（协议 §3：重启后 hello.lastReset = {state, ts}；App 据此判断成功再忘记设备）。写在核对之后，不影响核对 */
    { nvs_handle_t h3; if (nvs_open("kobi", NVS_READWRITE, &h3) == ESP_OK) { nvs_set_i32(h3, "x_freset", clean ? 1 : 2); nvs_set_i32(h3, "x_frts", (int32_t)time(NULL)); nvs_commit(h3); nvs_close(h3); } }
    if (clean) { vTaskDelay(pdMS_TO_TICKS(200)); esp_restart(); }
    return clean;
}

/* ================= BOOT 键：短按熄屏/唤醒（与 UI 熄屏状态同步）；长按显示进度，满 2 秒翻转，松手取消 ================= */
static void flip_and_restart(void)
{
    int32_t v = hal_kv_get_i32("flip", 0);
    hal_kv_set_i32("flip", !v);
    ESP_LOGW(TAG, "BOOT 长按：屏幕方向翻转 = %d，重启", (int)!v);
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}
extern void kui_screen_off(bool off);
extern bool kui_screen_is_off(void);
extern void kui_boot_hold(float progress);   /* <0 隐藏 */
static void hold_ui(void *p) { kui_boot_hold((float)(intptr_t)p / 1000.f); }
extern bool ai_voice_key(void);
/* r4：亮屏时短按先交给语音（会话中 = 打断，AI 页 = 开始说话），否则熄屏/亮屏 */
static void tog_ui(void *p) { (void)p; if (!kui_screen_is_off() && ai_voice_key()) return; kui_screen_off(!kui_screen_is_off()); }
static void boot_key(void *arg)
{
    (void)arg;
    uint32_t last = bsp_user_button_get_press_count();
    int held_ms = 0; bool shown = false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(50));
        bool down = false;
        if (bsp_button_get_pressed(BSP_BUTTON_ID_BOOT, &down) == ESP_OK && down) {
            held_ms += 50;
            if (held_ms >= 400) { shown = true; hal_ui_post(hold_ui, (void *)(intptr_t)((held_ms - 400) * 1000 / 1600)); }
            if (held_ms >= 2000) flip_and_restart();
            continue;
        }
        if (shown) { shown = false; hal_ui_post(hold_ui, (void *)(intptr_t)-1000); last = bsp_user_button_get_press_count(); held_ms = 0; continue; }   /* 松手取消，不算短按 */
        held_ms = 0;
        uint32_t n = bsp_user_button_get_press_count();
        if (n != last) { last = n; hal_ui_post(tog_ui, NULL); }   /* 读 UI 的熄屏状态再切换：自动熄屏后第一次短按即可唤醒 */
    }
}

/* ================= 初始化 · OTA 健康确认（r4.1，评审 §2「开机与升级」、协议 §12） =================
 * 新固件（PENDING_VERIFY）开机 90 秒后检查：界面心跳（UI 线程 5 秒内调用过 hal_ui_heartbeat）、数据分区可读写（实际写读删一个探测文件）。
 * 都通过 → 确认新版本；可选传感器（IMU / 温湿度 / RTC / 音频）初始化失败只记 degraded，不阻止确认。
 * 界面无响应先再等 30 秒复查；仍不通过或数据分区只读 → 原因写进 NVS（kobiboot/hreason），标记无效并重启，bootloader 回滚到旧版本；
 * 下一次开机 /info.health = {"ota":"rolled_back","reason":…}。不是 OTA 新固件（正常开机）时只记录状态，不做回滚。 */
static esp_timer_handle_t s_health;
static volatile uint32_t s_hb_tick;            /* 最近一次界面心跳（FreeRTOS tick） */
static uint32_t s_degraded; static char s_hstate[16] = "pending", s_hreason[96];
void hal_ui_heartbeat(void) { s_hb_tick = xTaskGetTickCount(); }
void hal_health_degrade(uint32_t bit) { s_degraded |= bit; }
static void toast_ui(void *m) { extern void kui_toast(const char *); kui_toast((const char *)m); }
static void kui_toast_safe(const char *m) { hal_ui_post(toast_ui, (void *)m); }   /* m 必须是常量字符串 */   /* main.c：1 imu、2 env、4 rtc、8 audio（与 kapi_dev 的 degraded 名称表一致） */
void hal_health_get(hal_health_t *h)
{
    memset(h, 0, sizeof *h);
    snprintf(h->ota, sizeof h->ota, "%s", s_hstate); snprintf(h->reason, sizeof h->reason, "%s", s_hreason); h->degraded = s_degraded;
}
static void health_load(void)
{
    nvs_handle_t h; if (nvs_open("kobiboot", NVS_READWRITE, &h) != ESP_OK) return;
    int32_t rb = 0; nvs_get_i32(h, "hrb", &rb);
    if (rb) {   /* 上一次开机的新固件没通过健康检查、已回滚：本次开机报告一次 */
        size_t n = sizeof s_hreason; if (nvs_get_str(h, "hreason", s_hreason, &n) != ESP_OK) s_hreason[0] = 0;
        snprintf(s_hstate, sizeof s_hstate, "rolled_back"); nvs_set_i32(h, "hrb", 0); nvs_commit(h);
    }
    nvs_close(h);
}
static bool data_rw_ok(void)
{
    if (s_data_ro) return false;
    const char *p = "/data/.health"; FILE *f = fopen(p, "w"); if (!f) return false;
    bool ok = fputs("ok", f) >= 0; ok &= fclose(f) == 0;
    char b[4] = ""; f = fopen(p, "r"); if (!f) return false; ok &= fgets(b, sizeof b, f) != NULL && !strcmp(b, "ok"); fclose(f);
    remove(p); return ok;
}
static int s_health_round, s_confirm_retry;
static void health_error(const char *msg)
{
    snprintf(s_hstate,sizeof s_hstate,"unknown");
    snprintf(s_hreason,sizeof s_hreason,"%s",msg);
    ESP_LOGE(TAG,"Health: %s",msg);
}
static void health_retry(const char *why)
{
    health_error(why);
    if (s_confirm_retry++<2 && esp_timer_start_once(s_health,10000000ULL)!=ESP_OK)
        health_error("无法安排健康复查");
}
static void health_cb(void *a)
{
    (void)a;
    int status=hal_ota_state();
    if (status<0) {health_retry("读取升级状态失败"); return;}
    bool pending=status==1;
    hh_in_t in = {.ui_age_ms = s_hb_tick ? (uint32_t)pdTICKS_TO_MS(xTaskGetTickCount() - s_hb_tick) : UINT32_MAX,
                  .data_mounted = !s_data_ro, .data_rw_ok = data_rw_ok(),
                  .imu_ok = !(s_degraded & HH_DEG_IMU), .env_ok = !(s_degraded & HH_DEG_ENV), .rtc_ok = !(s_degraded & HH_DEG_RTC), .audio_ok = !(s_degraded & HH_DEG_AUDIO)};
    hh_out_t out; ota_health_decide(&in, &out);   /* 决定逻辑在 kobi_core（tests/test_r41.c 覆盖三种失败） */
    if (out.confirm) {
        if (pending && !hal_ota_mark_valid()) {health_retry("确认升级失败");return;}
        hal_boot_healthy();
        if (strcmp(s_hstate,"rolled_back")) {
            snprintf(s_hstate,sizeof s_hstate,"confirmed");
            snprintf(s_hreason,sizeof s_hreason,"%s",out.degraded?out.reason:"");
        }
        return;
    }
    if (out.reboot && s_health_round++==0) {
        if (esp_timer_start_once(s_health,30000000ULL)!=ESP_OK) health_error("复查定时器启动失败");
        return;
    }
    snprintf(s_hreason, sizeof s_hreason, "%s", out.reason);
    ESP_LOGE(TAG, "健康检查未通过：%s", s_hreason);
    if (!pending) { snprintf(s_hstate, sizeof s_hstate, "confirmed"); return; }   /* 不是新 OTA 固件：只记录原因，无可回滚 */
    nvs_handle_t h;   /* 下一次开机（回滚后的旧版本若也是 r4.1+）在 /info.health 报告原因 */
    if (nvs_open("kobiboot", NVS_READWRITE, &h) == ESP_OK) { nvs_set_i32(h, "hrb", 1); nvs_set_str(h, "hreason", s_hreason); nvs_commit(h); nvs_close(h); }
    if (out.reboot) { ESP_LOGE(TAG, "新固件界面无响应：标记无效并回滚"); if (esp_ota_mark_app_invalid_rollback_and_reboot()!=ESP_OK) {
        health_error("无法回滚，请检查备用分区");
        if (nvs_open("kobiboot",NVS_READWRITE,&h)==ESP_OK) {nvs_set_i32(h,"hrb",0);nvs_commit(h);nvs_close(h);}
    } }
    else { snprintf(s_hstate, sizeof s_hstate, "pending"); kui_toast_safe("新固件未确认：数据分区不可写，重启后回到旧版本"); }   /* 数据区问题：不强制重启（用户可先导出） */
}
/* ================= r4 语音对话：给 kobi_voice 的音频操作（同一个 ES8311、同一把音频互斥量） ================= */
#include "kv_port_esp.h"
static bool kva_acq(int t)
{
    if (!g_audio_mx || xSemaphoreTake(g_audio_mx, pdMS_TO_TICKS(t)) != pdTRUE) { if (t >= 1000) s_mic_st = HAL_MIC_BUSY; return false; }
    if (!hal_audio_open()) { xSemaphoreGive(g_audio_mx); s_mic_st = HAL_MIC_CODEC; ESP_LOGE(TAG, "语音：ES8311 编解码器打开失败"); return false; }
    if (t >= 1000) s_mic_st = HAL_MIC_OK;   /* 唤醒词轮询（30 ms）不改状态 */
    return true;
}
static void kva_rel(void) { xSemaphoreGive(g_audio_mx); }
static int kva_read(int16_t *b, int n, int t) { (void)t; return audio_read(b,n) ? n : -1; }
static bool amp_ok;
static int kva_write(const int16_t *b, int n) { return amp_ok && audio_write(b,n) ? n : -1; }
static void kva_pow(bool on)
{
    amp_ok = false;
    if (!on) { if (bsp_board_pa_set(false)!=ESP_OK) ESP_LOGW(TAG,"PA off failed"); return; }
    if (s_vol<=0 || esp_codec_dev_set_out_vol(s_codec,s_vol)!=ESP_CODEC_DEV_OK ||
        esp_codec_dev_set_out_mute(s_codec,false)!=ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG,"Speaker muted or DAC unavailable (volume %d)",s_vol); return;
    }
    amp_ok = bsp_board_pa_set(true)==ESP_OK;
    if (!amp_ok) ESP_LOGE(TAG,"PA enable failed");
    else vTaskDelay(pdMS_TO_TICKS(30));
}
void hal_voice_init(void)
{
    static const kv_audio_ops_t ops = {.acquire = kva_acq, .release = kva_rel, .mic_read = kva_read, .spk_write = kva_write, .spk_power = kva_pow};
    kv_port_esp_init(&ops);
}

/* ================= r4.3.2：计算器大栈执行器（PSRAM 96 KB 栈；LVGL 任务栈只有 10 KB，见 calc.c） ================= */
#include "kobi_calc.h"
#include "freertos/idf_additions.h"
static SemaphoreHandle_t s_calc_mx, s_calc_go, s_calc_done;
static void (*volatile s_calc_fn)(void *); static void *volatile s_calc_arg;
static void calc_task(void *a)
{
    (void)a;
    for (;;) { xSemaphoreTake(s_calc_go, portMAX_DELAY); s_calc_fn(s_calc_arg); xSemaphoreGive(s_calc_done); }
}
static void calc_run(void (*fn)(void *), void *arg)
{
    xSemaphoreTake(s_calc_mx, portMAX_DELAY);
    s_calc_fn = fn; s_calc_arg = arg;
    xSemaphoreGive(s_calc_go); xSemaphoreTake(s_calc_done, portMAX_DELAY);
    xSemaphoreGive(s_calc_mx);
}
static void calc_runner_init(void)
{
    s_calc_mx = xSemaphoreCreateMutex(); s_calc_go = xSemaphoreCreateBinary(); s_calc_done = xSemaphoreCreateBinary();
    TaskHandle_t h = NULL;
    /* 优先级高于 LVGL：UI 线程同步等结果（一次计算 < 几毫秒）；栈放 PSRAM（任务只做纯计算，不在关 cache 时运行） */
    if (s_calc_mx && s_calc_go && s_calc_done && xTaskCreateWithCaps(calc_task, "calc", 96 * 1024, NULL, 6, &h, MALLOC_CAP_SPIRAM) == pdPASS) {
        calc_set_runner(calc_run);
        ESP_LOGI(TAG, "计算器执行任务：PSRAM 栈 96 KB");
    } else ESP_LOGE(TAG, "计算器执行任务创建失败：计算在 LVGL 栈上进行（深层嵌套可能溢出）");
}

void hal_esp_init(void)
{
    calc_runner_init();
    /* Recording reserves audio on the UI task and returns it on rec_task. */
    g_audio_mx = xSemaphoreCreateBinary();
    ESP_ERROR_CHECK(g_audio_mx ? ESP_OK : ESP_ERR_NO_MEM);
    xSemaphoreGive(g_audio_mx);
    s_bmx = xSemaphoreCreateMutex();
    data_mount();
    time_init();
    hal_net_init();
}
void hal_esp_post_ui(void)
{
    extern kobi_settings_t g_set;
    hal_volume_set(g_set.volume);
    hal_net_post_ui(s_boot.safe_mode);
    if (g_set.bt_on && !s_boot.safe_mode) hal_ble_enable(true);
    xTaskCreate(boot_key, "bootkey", 3072, NULL, 3, NULL);
    hal_boot_stage(BS_RUNNING);
    health_load();
    if (hal_ota_state()==0 && strcmp(s_hstate, "rolled_back")) snprintf(s_hstate, sizeof s_hstate, "confirmed");
    esp_timer_create_args_t ta = {.callback = health_cb, .name = "health"};
    if (esp_timer_create(&ta,&s_health)!=ESP_OK || esp_timer_start_once(s_health,90000000ULL)!=ESP_OK)
        health_error("无法启动健康检查");
}
