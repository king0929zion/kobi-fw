/* kobi_voice 真机端口（ESP-IDF 5.5.4，ESP32-C5）
 *   网络：esp-tls（证书包校验）做 wss/https；ws/http 用普通 socket（仅调试）
 *   线程：FreeRTOS；大块缓冲走 PSRAM
 *   音频：由 main 注册（hal_esp.c 持有 ES8311 codec 与音频互斥量），24 kHz 单声道
 *   唤醒：ESP-SR WakeNet9s「你好小智」，模型 srmodels.bin 嵌进应用镜像（不改分区表） */
#include "kv_core.h"
#include "kv_port_esp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_tls.h"
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>

#if KOBI_VOICE_HAVE_SR
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "model_path.h"
#endif

static const char *TAG = "kv";
static kv_audio_ops_t s_audio;

struct kv_conn { esp_tls_t *tls; int fd; bool audio_mode; };
static kv_conn_t *e_open(const char *host, int port, bool tls, int timeout_ms)
{
    kv_conn_t *c = (kv_conn_t *)calloc(1, sizeof *c);
    if (!c) return NULL;
    c->fd = -1;
    if (tls) {
        esp_tls_cfg_t cfg = {.crt_bundle_attach = esp_crt_bundle_attach, .timeout_ms = timeout_ms, .non_block = false};
        c->tls = esp_tls_init();
        if (!c->tls || esp_tls_conn_new_sync(host, (int)strlen(host), port, &cfg, c->tls) != 1) {
            if (c->tls) esp_tls_conn_destroy(c->tls);
            free(c); return NULL;
        }
        esp_tls_get_conn_sockfd(c->tls, &c->fd);
        return c;
    }
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *res = NULL;
    char ps[8]; snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &res) || !res) { free(c); return NULL; }
    c->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (c->fd < 0 || connect(c->fd, res->ai_addr, res->ai_addrlen)) { freeaddrinfo(res); if (c->fd >= 0) close(c->fd); free(c); return NULL; }
    freeaddrinfo(res);
    return c;
}
static bool e_audio_mode(kv_conn_t *c)
{
    /* TLS record may be partially available even after select(); a blocking read could turn
     * a receive timeout into a fatal mbedTLS error. Use WANT_READ/WRITE only for TTS. */
    int f = fcntl(c->fd, F_GETFL, 0);
    c->audio_mode = f >= 0 && fcntl(c->fd, F_SETFL, f | O_NONBLOCK) == 0;
    return c->audio_mode;
}
static int e_send(kv_conn_t *c, const void *b, size_t n)
{
    size_t o = 0;
    int64_t until = c->audio_mode ? esp_timer_get_time() + 10000000 : 0;
    while (o < n) {
        int k = c->tls ? (int)esp_tls_conn_write(c->tls, (const char *)b + o, n - o) : (int)send(c->fd, (const char *)b + o, n - o, 0);
        bool want_r = c->tls && k == ESP_TLS_ERR_SSL_WANT_READ;
        bool want_w = c->tls ? k == ESP_TLS_ERR_SSL_WANT_WRITE : c->audio_mode && k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
        if (want_r || want_w) {
            if (!c->audio_mode) continue;
            int64_t left = until - esp_timer_get_time();
            if (left <= 0) return -1;
            fd_set f; FD_ZERO(&f); FD_SET(c->fd, &f);
            struct timeval tv = {.tv_sec = left / 1000000, .tv_usec = left % 1000000};
            int r = select(c->fd + 1, want_r ? &f : NULL, want_w ? &f : NULL, NULL, &tv);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) return -1;
            continue;
        }
        if (k <= 0) return -1;
        o += (size_t)k;
    }
    return (int)n;
}
static int e_recv(kv_conn_t *c, void *b, size_t cap, int timeout_ms)
{
    /* TLS 层可能已缓存解密数据：先取，再 select */
    if (!(c->tls && esp_tls_get_bytes_avail(c->tls) > 0)) {
        fd_set rf; FD_ZERO(&rf); FD_SET(c->fd, &rf);
        struct timeval tv = {.tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000};
        int r = select(c->fd + 1, &rf, NULL, NULL, &tv);
        if (r == 0) return 0;
        if (r < 0) return errno == EINTR ? 0 : KV_CONN_ERROR;
    }
    int k = c->tls ? (int)esp_tls_conn_read(c->tls, b, cap) : (int)recv(c->fd, b, cap, 0);
    if (k == ESP_TLS_ERR_SSL_WANT_READ || k == ESP_TLS_ERR_SSL_WANT_WRITE) return 0;
    if (!c->tls && k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    return k > 0 ? k : k == 0 ? KV_CONN_EOF : KV_CONN_ERROR;
}
static void e_close(kv_conn_t *c)
{
    if (!c) return;
    if (c->tls) esp_tls_conn_destroy(c->tls); else if (c->fd >= 0) close(c->fd);
    free(c);
}

static bool e_acq(int t) { return s_audio.acquire ? s_audio.acquire(t) : false; }
static void e_rel(void) { if (s_audio.release) s_audio.release(); }
static int e_mic(int16_t *b, int n, int t) { return s_audio.mic_read ? s_audio.mic_read(b, n, t) : -1; }
static int e_spk(const int16_t *b, int n) { return s_audio.spk_write ? s_audio.spk_write(b, n) : -1; }
static void e_pow(bool on) { if (s_audio.spk_power) s_audio.spk_power(on); }
static uint32_t e_now(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static void e_sleep(int ms) { vTaskDelay(pdMS_TO_TICKS(ms > 0 ? ms : 1)); }
static uint32_t e_rand(void) { return esp_random(); }
typedef struct { void (*fn)(void *); void *arg; } th_t;
static void tramp(void *a) { th_t t = *(th_t *)a; free(a); t.fn(t.arg); vTaskDelete(NULL); }
static bool e_thread(void (*fn)(void *), void *arg, int stack, int prio, const char *name)
{
    th_t *t = (th_t *)malloc(sizeof *t); if (!t) return false;
    t->fn = fn; t->arg = arg;
    /* 栈放内部 RAM（TLS 握手与 I2S 需要），优先级低于 LVGL */
    if (xTaskCreate(tramp, name, (uint32_t)stack, t, (UBaseType_t)prio, NULL) != pdPASS) { free(t); return false; }
    return true;
}
static void *e_mx(void) { return xSemaphoreCreateMutex(); }
static void e_lock(void *m) { xSemaphoreTake((SemaphoreHandle_t)m, portMAX_DELAY); }
static void e_unlock(void *m) { xSemaphoreGive((SemaphoreHandle_t)m); }
static void *e_big(size_t n) { void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); return p ? p : malloc(n); }
static void e_log(const char *m) { ESP_LOGI(TAG, "%s", m); }

/* ---------------- WakeNet ---------------- */
#if KOBI_VOICE_HAVE_SR
extern const uint8_t kv_srmodels_start[] asm("_binary_srmodels_bin_start");
extern const uint8_t kv_srmodels_end[] asm("_binary_srmodels_bin_end");
static const esp_wn_iface_t *s_wn; static model_iface_data_t *s_wnd; static int s_chunk;
static bool wn_init(void)
{
    if (s_wnd) return true;
    size_t n = (size_t)(kv_srmodels_end - kv_srmodels_start);
    /* srmodels.bin 里的偏移按 4 字节对齐打包；嵌入段地址不保证对齐，复制到 PSRAM 的对齐缓冲 */
    uint8_t *root = (uint8_t *)heap_caps_aligned_alloc(16, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!root) return false;
    memcpy(root, kv_srmodels_start, n);
    srmodel_list_t *models = srmodel_load(root);
    if (!models || models->num <= 0) { ESP_LOGW(TAG, "wakenet: no model"); return false; }
    char *name = esp_srmodel_filter(models, ESP_WN_PREFIX, NULL);
    if (!name) return false;
    s_wn = (const esp_wn_iface_t *)esp_wn_handle_from_name(name);
    if (!s_wn) return false;
    s_wnd = s_wn->create(name, DET_MODE_95);
    if (!s_wnd) return false;
    s_chunk = s_wn->get_samp_chunksize(s_wnd);
    ESP_LOGI(TAG, "wakenet %s rate %d chunk %d", name, s_wn->get_samp_rate(s_wnd), s_chunk);
    return true;
}
static int e_wn_chunk(void) { return wn_init() ? s_chunk : 0; }
static bool e_wn_feed(const int16_t *pcm) { return s_wnd && s_wn->detect(s_wnd, (int16_t *)pcm) > 0; }
#else
static int e_wn_chunk(void) { return 0; }
static bool e_wn_feed(const int16_t *pcm) { (void)pcm; return false; }
#endif

static const kv_os_t KV_ESP = {
    .conn_open = e_open, .conn_send = e_send, .conn_recv = e_recv, .conn_close = e_close, .conn_audio_mode = e_audio_mode,
    .audio_acquire = e_acq, .audio_release = e_rel, .mic_read = e_mic, .spk_write = e_spk, .spk_power = e_pow,
    .now_ms = e_now, .sleep_ms = e_sleep, .rand32 = e_rand, .thread = e_thread, .mutex_new = e_mx, .lock = e_lock, .unlock = e_unlock,
    .big_alloc = e_big, .wn_chunk = e_wn_chunk, .wn_feed = e_wn_feed, .log = e_log,
};

void kv_port_esp_init(const kv_audio_ops_t *audio)
{
    if (audio) s_audio = *audio;
    kv_set_os(&KV_ESP);
}
