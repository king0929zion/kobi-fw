/* kobi_voice 主机端口：POSIX 线程 + 普通 TCP（连本地 mock 服务器），模拟麦克风与扬声器 */
#include "kv_core.h"
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <poll.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>
#include <errno.h>

struct kv_conn { int fd; };
static kv_conn_t *p_open(const char *host, int port, bool tls, int timeout_ms)
{
    (void)timeout_ms;
#ifndef KOBI_SIM
    extern int mock_port;
    if (tls && !strcmp(host,"api.deepseek.com")) { host="127.0.0.1"; port=mock_port; tls=false; }
#endif
    if (tls) return NULL;        /* 主机测试只连本地 mock */
    struct addrinfo hints = {0}, *res; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
    char ps[8]; snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &res)) return NULL;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0 || connect(fd, res->ai_addr, res->ai_addrlen)) { freeaddrinfo(res); if (fd >= 0) close(fd); return NULL; }
    freeaddrinfo(res);
    int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    kv_conn_t *c = (kv_conn_t *)calloc(1, sizeof *c); c->fd = fd; return c;
}
static int p_send(kv_conn_t *c, const void *b, size_t n)
{
    size_t o = 0;
    while (o < n) { ssize_t k = send(c->fd, (const char *)b + o, n - o, MSG_NOSIGNAL); if (k <= 0) { if (errno == EINTR) continue; return -1; } o += (size_t)k; }
    return (int)n;
}
static int p_recv(kv_conn_t *c, void *b, size_t cap, int timeout_ms)
{
    struct pollfd p = {.fd = c->fd, .events = POLLIN};
    int r = poll(&p, 1, timeout_ms);
    if (r == 0) return 0;
    if (r < 0) return errno == EINTR ? 0 : KV_CONN_ERROR;
    ssize_t k = recv(c->fd, b, cap, 0);
    if (k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    return k > 0 ? (int)k : k == 0 ? KV_CONN_EOF : KV_CONN_ERROR;
}
static void p_close(kv_conn_t *c) { if (c) { close(c->fd); free(c); } }

/* ---- 音频模拟 ---- */
pthread_mutex_t g_audio_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_audio_held;
volatile int g_mic_pos;                  /* 已读样本数 */
volatile int g_mic_speech_from = 12000, g_mic_speech_to = 48000;   /* 0.5 s 静音后说 1.5 s */
volatile int g_mic_fail;
volatile long g_spk_samples, g_spk_writes;
volatile int g_spk_power_on, g_spk_power_cycles, g_spk_tail_hold_ms, g_audio_released_while_speaker_on;
volatile int g_speed = 20;               /* 播放加速倍数 */
volatile int g_mic_speed = 10;           /* 麦克风加速倍数 */
static bool p_acq(int t) { (void)t; pthread_mutex_lock(&g_audio_lock); bool ok = !s_audio_held; if (ok) s_audio_held = 1; pthread_mutex_unlock(&g_audio_lock); return ok; }
static void p_rel(void) { pthread_mutex_lock(&g_audio_lock); if (g_spk_power_on) g_audio_released_while_speaker_on++; s_audio_held = 0; pthread_mutex_unlock(&g_audio_lock); }
static int p_mic(int16_t *b, int n, int t)
{
    (void)t;
    if (g_mic_fail) return -1;
    for (int i = 0; i < n; i++) {
        int k = g_mic_pos + i;
        b[i] = (k >= g_mic_speech_from && k < g_mic_speech_to) ? (int16_t)(6000 * sin(k * 0.13) * (0.6 + 0.4 * sin(k * 0.002))) : (int16_t)((rand() % 120) - 60);
    }
    g_mic_pos += n;
    usleep((useconds_t)(n * 1000000LL / 24000 / g_mic_speed));
    return n;
}
volatile int fail_spk;
static int p_spk(const int16_t *b, int n) { (void)b; if (fail_spk) return -1; g_spk_samples += n; g_spk_writes++; usleep((useconds_t)(n * 1000000LL / 24000 / g_speed)); return n; }
static void p_pow(bool on) { if (on && !g_spk_power_on) g_spk_power_cycles++; if (!on && g_spk_tail_hold_ms) usleep((useconds_t)g_spk_tail_hold_ms * 1000); g_spk_power_on = on; }
static uint32_t p_now(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000); }
static void p_sleep(int ms) { usleep((useconds_t)ms * 1000); }
static uint32_t p_rand(void) { return ((uint32_t)rand() << 16) ^ (uint32_t)rand(); }
typedef struct { void (*fn)(void *); void *arg; } th_t;
static void *tramp(void *a) { th_t t = *(th_t *)a; free(a); t.fn(t.arg); return NULL; }
static bool p_thread(void (*fn)(void *), void *arg, int st, int pr, const char *nm)
{
    (void)st; (void)pr; (void)nm;
    th_t *t = (th_t *)malloc(sizeof *t); t->fn = fn; t->arg = arg;
    pthread_t th; if (pthread_create(&th, NULL, tramp, t)) { free(t); return false; }
    pthread_detach(th); return true;
}
static void *p_mx(void) { pthread_mutex_t *m = (pthread_mutex_t *)malloc(sizeof *m); pthread_mutex_init(m, NULL); return m; }
static void p_lock(void *m) { pthread_mutex_lock((pthread_mutex_t *)m); }
static void p_unlock(void *m) { pthread_mutex_unlock((pthread_mutex_t *)m); }
static void *p_big(size_t n) { return malloc(n); }
char g_log[8192]; static pthread_mutex_t s_logmx = PTHREAD_MUTEX_INITIALIZER;
static void p_log(const char *m) { pthread_mutex_lock(&s_logmx); strncat(g_log, m, sizeof g_log - strlen(g_log) - 2); strcat(g_log, "\n"); pthread_mutex_unlock(&s_logmx); }
/* 唤醒词模拟：每 N 次 feed 命中一次（只测线程与互斥逻辑） */
volatile int g_wn_hit_after = -1, g_wn_feeds;
static int p_wn_chunk(void) { return g_wn_hit_after >= 0 ? 480 : 0; }
static bool p_wn_feed(const int16_t *x) { (void)x; g_wn_feeds++; return g_wn_hit_after >= 0 && g_wn_feeds == g_wn_hit_after; }

const kv_os_t KV_POSIX = {
    .conn_open = p_open, .conn_send = p_send, .conn_recv = p_recv, .conn_close = p_close,
    .audio_acquire = p_acq, .audio_release = p_rel, .mic_read = p_mic, .spk_write = p_spk, .spk_power = p_pow,
    .now_ms = p_now, .sleep_ms = p_sleep, .rand32 = p_rand, .thread = p_thread, .mutex_new = p_mx, .lock = p_lock, .unlock = p_unlock,
    .big_alloc = p_big, .wn_chunk = p_wn_chunk, .wn_feed = p_wn_feed, .log = p_log,
};
