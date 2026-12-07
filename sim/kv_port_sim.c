/* 模拟器的 kobi_voice 端口：默认无网络、无音频（只用于界面截图；语音状态由脚本 vev 命令注入事件）。
 * 设了环境变量 KV_SIM_MOCK=1 时改用 tests/kv_port_posix.c 的 POSIX 端口：真线程 + 普通 TCP 连本地 mock 服务器（tests/mock_voice_server.py），模拟麦克风与扬声器，用于界面联调。 */
#include "kv_core.h"
#include "lvgl.h"
#include <stdlib.h>
static kv_conn_t *s_open(const char *h, int p, bool t, int ms) { (void)h; (void)p; (void)t; (void)ms; return NULL; }
static int s_send(kv_conn_t *c, const void *b, size_t n) { (void)c; (void)b; (void)n; return -1; }
static int s_recv(kv_conn_t *c, void *b, size_t n, int ms) { (void)c; (void)b; (void)n; (void)ms; return -1; }
static void s_close(kv_conn_t *c) { (void)c; }
static bool s_acq(int t) { (void)t; return false; }
static void s_rel(void) {}
static int s_mic(int16_t *b, int n, int t) { (void)b; (void)n; (void)t; return -1; }
static int s_spk(const int16_t *b, int n) { (void)b; return n; }
static void s_pow(bool on) { (void)on; }
static uint32_t s_now(void) { return lv_tick_get(); }
static void s_sleep(int ms) { (void)ms; }
static uint32_t s_rand(void) { return (uint32_t)rand(); }
static bool s_thread(void (*fn)(void *), void *a, int st, int pr, const char *n) { (void)fn; (void)a; (void)st; (void)pr; (void)n; return false; }
static int s_mxv;
static void *s_mx(void) { return &s_mxv; }
static void s_lock(void *m) { (void)m; }
static void s_unlock(void *m) { (void)m; }
static void *s_big(size_t n) { return malloc(n); }
static int s_wnc(void) { return 480; }   /* 截图里显示「唤醒词可用」（真机由 WakeNet 初始化结果决定） */
static bool s_wnf(const int16_t *p) { (void)p; return false; }
static const kv_os_t KV_SIM = {.conn_open = s_open, .conn_send = s_send, .conn_recv = s_recv, .conn_close = s_close,
    .audio_acquire = s_acq, .audio_release = s_rel, .mic_read = s_mic, .spk_write = s_spk, .spk_power = s_pow,
    .now_ms = s_now, .sleep_ms = s_sleep, .rand32 = s_rand, .thread = s_thread, .mutex_new = s_mx, .lock = s_lock, .unlock = s_unlock,
    .big_alloc = s_big, .wn_chunk = s_wnc, .wn_feed = s_wnf, .log = NULL};
extern const kv_os_t KV_POSIX;
void kv_sim_port_init(void) { kv_set_os(getenv("KV_SIM_MOCK") ? &KV_POSIX : &KV_SIM); }
