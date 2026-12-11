/* 主机端 HTTP 服务（POSIX）：把 /api/v1 请求交给 kapi_handle()，并提供 WebSocket 事件通道。
 * 模拟器（sim --http 8787）与主机测试（tests/test_api.c）共用。只用于联调，不在固件里编译。 */
#include "kapi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <pthread.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

static void (*s_lock)(void), (*s_unlock)(void);
static void L(void) { if (s_lock) s_lock(); }
static void U(void) { if (s_unlock) s_unlock(); }

/* ---- SHA-1（只用于 WebSocket 握手） ---- */
static void sha1(const uint8_t *d, size_t n, uint8_t out[20])
{
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    size_t tot = ((n + 8) / 64 + 1) * 64; uint8_t *m = calloc(tot, 1); memcpy(m, d, n); m[n] = 0x80;
    uint64_t bits = (uint64_t)n * 8; for (int i = 0; i < 8; i++) m[tot - 1 - i] = (uint8_t)(bits >> (8 * i));
    for (size_t o = 0; o < tot; o += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++) w[i] = (uint32_t)m[o + 4 * i] << 24 | (uint32_t)m[o + 4 * i + 1] << 16 | (uint32_t)m[o + 4 * i + 2] << 8 | m[o + 4 * i + 3];
        for (int i = 16; i < 80; i++) { uint32_t x = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16]; w[i] = x << 1 | x >> 31; }
        uint32_t a = h[0], b = h[1], c = h[2], dd = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & dd); k = 0x5A827999; } else if (i < 40) { f = b ^ c ^ dd; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & dd) | (c & dd); k = 0x8F1BBCDC; } else { f = b ^ c ^ dd; k = 0xCA62C1D6; }
            uint32_t t = (a << 5 | a >> 27) + f + e + k + w[i]; e = dd; dd = c; c = b << 30 | b >> 2; b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += dd; h[4] += e;
    }
    free(m);
    for (int i = 0; i < 5; i++) { out[4 * i] = h[i] >> 24; out[4 * i + 1] = h[i] >> 16; out[4 * i + 2] = h[i] >> 8; out[4 * i + 3] = h[i]; }
}

static bool send_all(int fd, const void *d, size_t n) { const char *p = d; while (n) { ssize_t k = send(fd, p, n, MSG_NOSIGNAL); if (k <= 0) return false; p += k; n -= (size_t)k; } return true; }
static const char *reason(int st)
{
    switch (st) { case 200: return "OK"; case 201: return "Created"; case 202: return "Accepted"; case 400: return "Bad Request"; case 401: return "Unauthorized"; case 404: return "Not Found";
    case 405: return "Method Not Allowed"; case 409: return "Conflict"; case 413: return "Payload Too Large"; case 423: return "Locked"; case 429: return "Too Many Requests"; case 504: return "Gateway Timeout"; case 507: return "Insufficient Storage"; default: return "Error"; }
}
static void respond2(int fd, int st, const char *ctype, const char *body, size_t len, const char *xsize, const char *xh)
{
    char xx[400] = ""; size_t k = 0;   /* r4.3：额外响应头 "Name: value\n" → CRLF */
    for (const char *p = xh ? xh : ""; *p && k + 3 < sizeof xx; p++) { if (*p == '\n') { xx[k++] = '\r'; xx[k++] = '\n'; } else xx[k++] = *p; }
    xx[k] = 0;
    char h[1024]; int n = snprintf(h, sizeof h, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n%s%s%s%sConnection: close\r\n\r\n", st, reason(st), ctype ? ctype : "application/json; charset=utf-8", len,
                                  xsize && *xsize ? "X-Kobi-Size: " : "", xsize && *xsize ? xsize : "", xsize && *xsize ? "\r\n" : "", xx);
    send_all(fd, h, (size_t)n); if (len) send_all(fd, body, len);
}
static void respond(int fd, int st, const char *ctype, const char *body, size_t len, const char *xsize) { respond2(fd, st, ctype, body, len, xsize, NULL); }
static bool ws_send(int fd, const char *s)
{
    size_t n = strlen(s); uint8_t h[10]; int hl;
    h[0] = 0x81; if (n < 126) { h[1] = (uint8_t)n; hl = 2; } else if (n < 65536) { h[1] = 126; h[2] = n >> 8; h[3] = n & 255; hl = 4; } else { h[1] = 127; for (int i = 0; i < 8; i++) h[2 + i] = (uint8_t)((uint64_t)n >> (56 - 8 * i)); hl = 10; }
    return send_all(fd, h, (size_t)hl) && send_all(fd, s, n);
}
static void ws_loop(int fd, const char *key, const char *tok)
{
    char acc[128]; snprintf(acc, sizeof acc, "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
    uint8_t dg[20]; sha1((uint8_t *)acc, strlen(acc), dg); char b64[40]; kc_b64enc(dg, 20, b64, sizeof b64, false);
    char h[256]; int n = snprintf(h, sizeof h, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", b64);
    if (!send_all(fd, h, (size_t)n)) return;
    L(); uint32_t last = kapi_seq(); U();
    char hello[96]; snprintf(hello, sizeof hello, "{\"type\":\"hello\",\"seq\":%u,\"boot\":\"%s\"}", (unsigned)last, kapi_boot_id());
    if (!ws_send(fd, hello)) return;
    /* r4.1：发送超时 3 秒（慢客户端不拖住设备）；每 20 秒 ping；令牌被撤销后 1 秒内关闭连接 */
    struct timeval sto = {3, 0}; setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &sto, sizeof sto);
    int idle = 0;
    for (;;) {
        if (++idle >= 200) { idle = 0; char pg[64]; L(); snprintf(pg, sizeof pg, "{\"type\":\"ping\",\"seq\":%u}", (unsigned)kapi_seq()); U(); if (!ws_send(fd, pg)) return; }
        if (idle % 10 == 0) { L(); bool still = kapi_token_ok(tok); U(); if (!still) { uint8_t c[2] = {0x88, 0}; send_all(fd, c, 2); return; } }
        fd_set r; FD_ZERO(&r); FD_SET(fd, &r); struct timeval tv = {0, 100000};
        int k = select(fd + 1, &r, NULL, NULL, &tv);
        if (k > 0) {
            uint8_t hh[2]; if (recv(fd, hh, 2, MSG_WAITALL) != 2) return;
            int op = hh[0] & 15; uint64_t len = hh[1] & 127; uint8_t ext[8], mask[4] = {0};
            if (len == 126) { if (recv(fd, ext, 2, MSG_WAITALL) != 2) return; len = (uint64_t)ext[0] << 8 | ext[1]; }
            else if (len == 127) { if (recv(fd, ext, 8, MSG_WAITALL) != 8) return; len = 0; for (int i = 0; i < 8; i++) len = len << 8 | ext[i]; }
            if (hh[1] & 0x80 && recv(fd, mask, 4, MSG_WAITALL) != 4) return;
            if (len > 4096) return;
            uint8_t pl[4096]; if (len && recv(fd, pl, (size_t)len, MSG_WAITALL) != (ssize_t)len) return;
            for (uint64_t i = 0; i < len; i++) pl[i] ^= mask[i % 4];
            if (op == 8) { uint8_t c[2] = {0x88, 0}; send_all(fd, c, 2); return; }
            if (op == 9) { uint8_t p[2] = {0x8A, (uint8_t)len}; send_all(fd, p, 2); send_all(fd, pl, (size_t)len); }
        } else if (k < 0 && errno != EINTR) return;
        L(); uint32_t cur = kapi_seq(); char *batch[64]; int nb = 0;
        if (cur > last) { if (cur - last > 64) last = cur - 64; for (uint32_t q = last + 1; q <= cur && nb < 64; q++) { const char *e = kapi_event_at(q); if (e) batch[nb++] = strdup(e); } last = cur; }
        U();
        for (int i = 0; i < nb; i++) { bool ok = ws_send(fd, batch[i]); free(batch[i]); if (!ok) { for (int j = i + 1; j < nb; j++) free(batch[j]); return; } }
    }
}
static char *hdr(char *headers, const char *name)
{
    size_t nl = strlen(name);
    for (char *p = headers; p && *p; ) {
        char *e = strstr(p, "\r\n"); if (!e) break;
        if ((size_t)(e - p) > nl + 1 && !strncasecmp(p, name, nl) && p[nl] == ':') { char *v = p + nl + 1; while (*v == ' ') v++; size_t l = (size_t)(e - v); char *o = malloc(l + 1); memcpy(o, v, l); o[l] = 0; return o; }
        p = e + 2;
    }
    return NULL;
}
static void *conn(void *arg)
{
    int fd = (int)(intptr_t)arg; char *buf = malloc(16384); size_t n = 0; char *he = NULL;
    while (n < 16383) { ssize_t k = recv(fd, buf + n, 16383 - n, 0); if (k <= 0) goto done; n += (size_t)k; buf[n] = 0; if ((he = strstr(buf, "\r\n\r\n"))) break; }
    if (!he) goto done;
    *he = 0; char *body0 = he + 4; size_t have = n - (size_t)(body0 - buf);
    char method[8] = "", target[1024] = ""; sscanf(buf, "%7s %1023s", method, target);
    char *hs = strstr(buf, "\r\n"); hs = hs ? hs + 2 : buf; strcat(hs, "\r\n");
    char *cl = hdr(hs, "Content-Length"), *au = hdr(hs, "Authorization"), *cf = hdr(hs, "X-Kobi-Confirm"), *up = hdr(hs, "Upgrade"), *wk = hdr(hs, "Sec-WebSocket-Key"), *pv = hdr(hs, "X-Kobi-Proto");
    long clen = cl ? atol(cl) : 0;
    char *q = strchr(target, '?'); if (q) *q++ = 0;
    if (clen > KAPI_BODY_MAX) { size_t left = (size_t)clen - have; char junk[4096]; while (left) { ssize_t k = recv(fd, junk, left < sizeof junk ? left : sizeof junk, 0); if (k <= 0) break; left -= (size_t)k; }
        const char *e = "{\"error\":{\"code\":\"too_large\",\"message\":\"请求体超过 512 KiB\"}}"; respond(fd, 413, NULL, e, strlen(e), NULL); goto hdone; }
    char *body = malloc((size_t)clen + 1); size_t got = have < (size_t)clen ? have : (size_t)clen; memcpy(body, body0, got);
    while ((long)got < clen) { ssize_t k = recv(fd, body + got, (size_t)clen - got, 0); if (k <= 0) break; got += (size_t)k; }
    body[got] = 0;
    extern bool sim_http_debug(const char *path, const char *query, char *out, size_t cap) __attribute__((weak));
    char dbg[16384];
    if (!strncmp(target, "/__sim/", 7) && sim_http_debug) { L(); bool ok = sim_http_debug(target, q, dbg, sizeof dbg); U(); if (ok) respond(fd, 200, NULL, dbg, strlen(dbg), NULL); else respond(fd, 404, NULL, "{}", 2, NULL); }
    else if (!strcmp(target, "/__mock/code")) {
        L(); const char *c = kapi_debug_pair_code(); char o[64]; if (c) snprintf(o, sizeof o, "{\"code\":\"%s\"}", c); else snprintf(o, sizeof o, "{\"code\":null}"); U();
        respond(fd, 200, NULL, o, strlen(o), NULL);
    } else if (!strcmp(target, "/__mock/pairwindow")) {   /* r4.1：测试替身在机身打开 / 关闭「配对新手机」窗口；body {"open":false} 关，其余（含空 body）开 3 分钟 */
        bool open = !(body && strstr(body, "\"open\"") && strstr(body, "false"));
        L(); extern void kapi_pair_window_open(int), kapi_pair_window_close(void); extern bool kapi_pair_window_is_open(void); extern int kapi_pair_window_left(void);
        if (open) kapi_pair_window_open(180); else kapi_pair_window_close();
        char o[80]; int lf = kapi_pair_window_left(); bool isop = kapi_pair_window_is_open(); U();
        if (lf < 0) snprintf(o, sizeof o, "{\"open\":%s,\"expiresIn\":null}", isop ? "true" : "false"); else snprintf(o, sizeof o, "{\"open\":%s,\"expiresIn\":%d}", isop ? "true" : "false", lf);
        respond(fd, 200, NULL, o, strlen(o), NULL);
    } else if (!strcmp(target, "/__mock/confirm")) {   /* r4.1：测试替身按下设备确认框的「确认 / 取消」；GET ?yes=1|0，或 POST {"accept":true|false}（App 1.0.2 测试替身的写法） */
        bool yes = !(q && strstr(q, "yes=0")) && !(body && strstr(body, "\"accept\"") && strstr(body, "false"));
        L(); const char *id = kapi_debug_pending_confirm(); char o[64]; snprintf(o, sizeof o, "{\"task\":%s%s%s}", id ? "\"" : "", id ? id : "null", id ? "\"" : ""); if (id) kapi_confirm(id, yes); U();
        respond(fd, 200, NULL, o, strlen(o), NULL);
    } else if (!strcmp(method, "GET") && !strcmp(target, "/api/v1/ws")) {
        char tok[128] = ""; if (q) { char *t = strstr(q, "token="); if (t) { sscanf(t + 6, "%127[^&]", tok); } }
        L(); bool ok = kapi_token_ok(au ? au : tok); U();
        if (!ok) { const char *e = "{\"error\":{\"code\":\"unauthorized\",\"message\":\"需要配对令牌\"}}"; respond(fd, 401, NULL, e, strlen(e), NULL); }
        else if (!up || strcasecmp(up, "websocket") || !wk) { const char *e = "{\"error\":{\"code\":\"bad_value\",\"message\":\"需要 WebSocket 升级\"}}"; respond(fd, 400, NULL, e, strlen(e), NULL); }
        else { char t2[160]; snprintf(t2, sizeof t2, "%s", au ? au : tok); ws_loop(fd, wk, t2); }
    } else {
        kapi_req_t rq = {method, target, q, body, got, au, cf, pv}; kapi_resp_t rs;
        L(); kapi_handle(&rq, &rs); U();
        respond2(fd, rs.status, rs.ctype, rs.body, rs.len, rs.xsize, rs.xh); free(rs.body);
    }
    free(body);
hdone:
    free(cl); free(au); free(cf); free(up); free(wk); free(pv);
done:
    free(buf); shutdown(fd, SHUT_RDWR); close(fd); return NULL;
}
static int s_srv = -1;
static void *acceptor(void *a)
{
    (void)a;
    for (;;) { int c = accept(s_srv, NULL, NULL); if (c < 0) { if (errno == EINTR) continue; break; } pthread_t t; pthread_create(&t, NULL, conn, (void *)(intptr_t)c); pthread_detach(t); }
    return NULL;
}
bool kapi_http_start(int port, void (*lock)(void), void (*unlock)(void))
{
    s_lock = lock; s_unlock = unlock;
    s_srv = socket(AF_INET, SOCK_STREAM, 0); int one = 1; setsockopt(s_srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {0}; a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s_srv, (struct sockaddr *)&a, sizeof a) || listen(s_srv, 16)) { perror("kapi_http"); return false; }
    pthread_t t; pthread_create(&t, NULL, acceptor, NULL); pthread_detach(t);
    printf("Kobi 设备管理协议 v1：http://127.0.0.1:%d/api/v1/hello\n", port); fflush(stdout);
    return true;
}
