/* kobi_voice 网络：WebSocket 客户端（RFC 6455）与 HTTP/1.1 POST 流式（chunked / content-length / close）。
 * 只依赖 kv_os_t 的 conn_*，真机走 esp-tls（wss/https），主机测试走普通 TCP（ws/http mock）。 */
#include "kv_core.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <errno.h>

#define OS kv_os()

static int strncasecmp_(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) { int x = tolower((unsigned char)a[i]), y = tolower((unsigned char)b[i]); if (x != y || !x) return x - y; }
    return 0;
}
static const char *hdr_find(const char *hdrs, const char *name)
{
    size_t nl = strlen(name);
    for (const char *p = hdrs; p && *p; ) {
        if (!strncasecmp_(p, name, nl) && p[nl] == ':') { p += nl + 1; while (*p == ' ' || *p == '\t') p++; return p; }
        p = strstr(p, "\r\n"); if (p) p += 2;
    }
    return NULL;
}
static bool grow(uint8_t **b, size_t *cap, size_t need)
{
    if (need <= *cap) return true;
    size_t n = *cap ? *cap : 2048; while (n < need) n *= 2;
    uint8_t *x = (uint8_t *)realloc(*b, n); if (!x) return false;
    *b = x; *cap = n; return true;
}

/* 读到 "\r\n\r\n"，多读的部分留在 ws->rx */
static int read_headers(kv_conn_t *c, uint8_t **buf, size_t *len, size_t *cap, int timeout_ms, size_t *hdr_end, volatile bool *abort)
{
    uint32_t t0 = OS->now_ms();
    while (1) {
        if (abort && *abort) return -3;
        if (*len >= 4) {
            for (size_t i = 0; i + 3 < *len; i++) if (!memcmp(*buf + i, "\r\n\r\n", 4)) { *hdr_end = i + 4; return 0; }
        }
        if (*len > 16384) return -1;
        if (!grow(buf, cap, *len + 1024 + 1)) return -1;
        int left = timeout_ms - (int)(OS->now_ms() - t0); if (left <= 0) return -2;
        int r = OS->conn_recv(c, *buf + *len, *cap - *len - 1, left > 200 ? 200 : left);
        if (r < 0) return -1;
        *len += (size_t)r;
    }
}

/* ================= WebSocket ================= */
int kv_ws_connect(kv_ws_t *ws, const char *url, const char *headers, int timeout_ms)
{
    memset(ws, 0, sizeof *ws);
    kv_url_t u; if (!kv_url_parse(url, &u)) return -1;
    ws->c = OS->conn_open(u.host, u.port, u.tls, timeout_ms);
    if (!ws->c) return -1;
    uint8_t nonce[16]; for (int i = 0; i < 16; i += 4) { uint32_t r = OS->rand32(); memcpy(nonce + i, &r, 4); }
    char key[32]; kv_b64_encode(nonce, 16, key);
    size_t hl = headers ? strlen(headers) : 0;
    char *req = (char *)malloc(512 + strlen(u.path) + hl);
    if (!req) { kv_ws_close(ws); return -1; }
    char hostport[140];
    if ((u.tls && u.port == 443) || (!u.tls && u.port == 80)) snprintf(hostport, sizeof hostport, "%s", u.host);
    else snprintf(hostport, sizeof hostport, "%s:%d", u.host, u.port);
    int n = sprintf(req, "GET %s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                         "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nUser-Agent: KobiOS/r4\r\n%s\r\n",
                    u.path, hostport, key, headers ? headers : "");
    int s = OS->conn_send(ws->c, req, (size_t)n);
    memset(req, 0, (size_t)n); free(req);           /* 请求头里有 Key：用完清零 */
    if (s < 0) { kv_ws_close(ws); return -1; }
    size_t he = 0;
    int r = read_headers(ws->c, &ws->rx, &ws->rx_len, &ws->rx_cap, timeout_ms, &he, NULL);
    if (r) { kv_ws_close(ws); return r; }
    char save = (char)ws->rx[he - 1]; ws->rx[he - 1] = 0;
    const char *h = (const char *)ws->rx;
    int st = 0; sscanf(h, "HTTP/%*s %d", &st); ws->http_status = st;
    bool ok = st == 101;
    if (ok) {
        /* 校验 Sec-WebSocket-Accept = base64(sha1(key + GUID)) */
        char cat[80]; snprintf(cat, sizeof cat, "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
        uint8_t dg[20]; kv_sha1((const uint8_t *)cat, strlen(cat), dg);
        char exp[32]; kv_b64_encode(dg, 20, exp);
        const char *acc = hdr_find(strstr(h, "\r\n") ? strstr(h, "\r\n") + 2 : h, "Sec-WebSocket-Accept");
        ok = acc && !strncmp(acc, exp, strlen(exp));
    }
    ws->rx[he - 1] = (uint8_t)save;
    memmove(ws->rx, ws->rx + he, ws->rx_len - he); ws->rx_len -= he;
    if (!ok) { kv_ws_close(ws); return st == 401 || st == 403 ? -401 : -1; }
    return 0;
}

int kv_ws_send(kv_ws_t *ws, int op, const void *data, size_t len)
{
    if (!ws->c || ws->closed) return -1;
    uint8_t hdr[14]; size_t hn = 0;
    hdr[hn++] = (uint8_t)(0x80 | (op & 0x0F));
    if (len < 126) hdr[hn++] = (uint8_t)(0x80 | len);
    else if (len < 65536) { hdr[hn++] = 0x80 | 126; hdr[hn++] = (uint8_t)(len >> 8); hdr[hn++] = (uint8_t)len; }
    else { hdr[hn++] = 0x80 | 127; for (int i = 7; i >= 0; i--) hdr[hn++] = (uint8_t)((uint64_t)len >> (8 * i)); }
    uint32_t m = OS->rand32(); uint8_t mask[4]; memcpy(mask, &m, 4);
    memcpy(hdr + hn, mask, 4); hn += 4;
    /* 一次写出：头 + 掩码后的负载（分块掩码，避免整块复制大音频） */
    uint8_t chunk[1024]; size_t off = 0;
    memcpy(chunk, hdr, hn); size_t cn = hn;
    const uint8_t *p = (const uint8_t *)data;
    while (off < len || cn) {
        while (off < len && cn < sizeof chunk) { chunk[cn++] = p[off] ^ mask[off & 3]; off++; }
        if (OS->conn_send(ws->c, chunk, cn) < 0) { ws->closed = true; return -1; }
        cn = 0;
    }
    return (int)len;
}
int kv_ws_send_text(kv_ws_t *ws, const char *s) { return kv_ws_send(ws, KV_WS_TEXT, s, strlen(s)); }

/* 尝试从 rx 里取一帧；返回 1 取到，0 不完整 */
static int take_frame(kv_ws_t *ws, int *op, bool *fin, uint8_t **pl, size_t *plen, size_t *used)
{
    if (ws->rx_len < 2) return 0;
    uint8_t *b = ws->rx;
    *fin = b[0] & 0x80; *op = b[0] & 0x0F;
    bool masked = b[1] & 0x80; uint64_t l = b[1] & 0x7F; size_t h = 2;
    if (l == 126) { if (ws->rx_len < 4) return 0; l = (uint64_t)b[2] << 8 | b[3]; h = 4; }
    else if (l == 127) { if (ws->rx_len < 10) return 0; l = 0; for (int i = 0; i < 8; i++) l = l << 8 | b[2 + i]; h = 10; }
    if (masked) h += 4;
    if (l > 4u * 1024 * 1024) return -1;
    if (ws->rx_len < h + l) return 0;
    *pl = b + h; *plen = (size_t)l;
    if (masked) for (size_t i = 0; i < l; i++) (*pl)[i] ^= b[h - 4 + (i & 3)];
    *used = h + (size_t)l;
    return 1;
}
int kv_ws_recv(kv_ws_t *ws, int timeout_ms)
{
    if (!ws->c) return -1;
    uint32_t t0 = OS->now_ms();
    while (1) {
        int op; bool fin; uint8_t *pl; size_t pn, used;
        int t = take_frame(ws, &op, &fin, &pl, &pn, &used);
        if (t < 0) { ws->closed = true; return -1; }
        if (t == 1) {
            int ret = 0;
            if (op == KV_WS_PING) { kv_ws_send(ws, KV_WS_PONG, pl, pn); }
            else if (op == KV_WS_PONG) { }
            else if (op == KV_WS_CLOSE) {
                ws->close_code = pn >= 2 ? (pl[0] << 8 | pl[1]) : 1005;
                if (!ws->closed) { uint8_t cc[2] = {0x03, 0xE8}; kv_ws_send(ws, KV_WS_CLOSE, cc, 2); }
                ws->closed = true; ret = KV_WS_CLOSE;
            } else {
                if (op == KV_WS_TEXT || op == KV_WS_BIN) { ws->msg_op = op; ws->msg_len = 0; }
                if (!grow(&ws->msg, &ws->msg_cap, ws->msg_len + pn + 1)) { ws->closed = true; return -1; }
                memcpy(ws->msg + ws->msg_len, pl, pn); ws->msg_len += pn; ws->msg[ws->msg_len] = 0;
                if (fin) ret = ws->msg_op;
            }
            memmove(ws->rx, ws->rx + used, ws->rx_len - used); ws->rx_len -= used;
            if (ret) return ret;
            continue;
        }
        if (ws->closed) return -1;
        int left = timeout_ms - (int)(OS->now_ms() - t0);
        if (left <= 0) return 0;
        if (!grow(&ws->rx, &ws->rx_cap, ws->rx_len + 4096)) { ws->closed = true; return -1; }
        int r = OS->conn_recv(ws->c, ws->rx + ws->rx_len, ws->rx_cap - ws->rx_len, left);
        if (r < 0) { ws->closed = true; return -1; }
        ws->rx_len += (size_t)r;
        if (r == 0 && left <= 0) return 0;
    }
}
void kv_ws_close(kv_ws_t *ws)
{
    if (ws->c) {
        if (!ws->closed) { uint8_t cc[2] = {0x03, 0xE8}; kv_ws_send(ws, KV_WS_CLOSE, cc, 2); }
        OS->conn_close(ws->c); ws->c = NULL;
    }
    free(ws->rx); free(ws->msg);
    ws->rx = ws->msg = NULL; ws->rx_len = ws->rx_cap = ws->msg_len = ws->msg_cap = 0;
    ws->closed = true;
}

/* ================= HTTP POST 流式 ================= */
int kv_http_post_stream(const char *url, const char *headers, const char *body, int timeout_ms,
                        void (*on_data)(const char *d, size_t n, void *ud), void *ud, volatile bool *abort)
{
    return kv_http_post_ex(url, headers, body, strlen(body), timeout_ms, on_data, ud, abort, NULL, NULL, 0);
}
/* r4.2：通用版（二进制 body、调用方自带 Content-Type、可取回一个响应头），供应商层的 ASR / TTS / LLM 请求共用 */
static bool has_hdr(const char *hs, const char *name)
{
    size_t nl = strlen(name);
    for (const char *p = hs; p && *p; ) {
        if (!strncasecmp_(p, name, nl) && p[nl] == ':') return true;
        p = strstr(p, "\r\n"); if (p) p += 2;
    }
    return false;
}
static int http_post(const char *url, const char *headers, const void *body, size_t bl, int timeout_ms,
                    void (*on_data)(const char *d, size_t n, void *ud), void *ud, volatile bool *abort,
                    const char *want_hdr, char *hdr_out, size_t hcap, kv_http_audio_t *audio, int total_ms)
{
    if (audio) memset(audio, 0, sizeof *audio);
    if (hdr_out && hcap) hdr_out[0] = 0;
    if (!OS) return -1;
    if (audio && abort && *abort) return -3;
    kv_url_t u; if (!kv_url_parse(url, &u)) return -1;
    kv_conn_t *c = OS->conn_open(u.host, u.port, u.tls, timeout_ms < 10000 ? timeout_ms : 10000);
    if (!c) return -1;
    if (audio && abort && *abort) { OS->conn_close(c); return -3; }
    if (audio && OS->conn_audio_mode && !OS->conn_audio_mode(c)) { OS->conn_close(c); return -1; }
    size_t hl = headers ? strlen(headers) : 0;
    char *req = (char *)malloc(400 + strlen(u.path) + hl);
    if (!req) { OS->conn_close(c); return -1; }
    bool own_ct = headers && has_hdr(headers, "Content-Type");
    int n = sprintf(req, "POST %s HTTP/1.1\r\nHost: %s\r\n%s"
                         "User-Agent: KobiOS/r4.2\r\nConnection: close\r\nContent-Length: %u\r\n%s\r\n",
                    u.path, u.host, own_ct ? "" : "Content-Type: application/json\r\nAccept: text/event-stream\r\n", (unsigned)bl, headers ? headers : "");
    int s = OS->conn_send(c, req, (size_t)n);
    memset(req, 0, (size_t)n); free(req);
    if (s < 0 || (bl && OS->conn_send(c, body, bl) < 0)) { OS->conn_close(c); return -1; }
    uint8_t *buf = NULL; size_t len = 0, cap = 0, he = 0;
    uint32_t began = OS->now_ms();
    int r = read_headers(c, &buf, &len, &cap, total_ms > 0 && total_ms < timeout_ms ? total_ms : timeout_ms, &he, audio ? abort : NULL);
    if (r) { free(buf); OS->conn_close(c); return r; }
    buf[he - 1] = 0;
    int status = 0; sscanf((const char *)buf, "HTTP/%*s %d", &status);
    if (want_hdr && hdr_out && hcap && !strcmp(want_hdr, ":status")) snprintf(hdr_out, hcap, "%d", status);   /* 在第一次 on_data 之前就可读 */
    else if (want_hdr && hdr_out && hcap) {
        const char *v = hdr_find((const char *)buf, want_hdr);
        if (v) { size_t k = 0; while (v[k] && v[k] != '\r' && v[k] != '\n' && k + 1 < hcap) { hdr_out[k] = v[k]; k++; } hdr_out[k] = 0; }
    }
    if (audio) {
        audio->status = status;
        if (status != 200) { free(buf); OS->conn_close(c); return status > 0 ? status : -1; }
        const char *ct = hdr_find((const char *)buf, "Content-Type");
        if (ct) {
            size_t k = strcspn(ct, "\r\n");
            if (k >= sizeof audio->content_type) k = sizeof audio->content_type - 1;
            memcpy(audio->content_type, ct, k);
        }
    }
    const char *te = hdr_find((const char *)buf, "Transfer-Encoding");
    const char *cl = hdr_find((const char *)buf, "Content-Length");
    bool chunked = te && !strncasecmp_(te, "chunked", 7);
    if (audio && te) {
        const char *end = te + strcspn(te, "\r\n");
        while (end > te && (end[-1] == ' ' || end[-1] == '\t')) end--;
        if (end - te != 7 || !chunked) { free(buf); OS->conn_close(c); return KV_HTTP_BAD_FRAME; }
    }
    long remain = cl && !audio ? atol(cl) : -1;
    /* 未声明长度的旧接口仍允许靠关闭连接结束；严格模式只对合成启用。 */
    if (audio && !chunked && cl) {
        char *end;
        errno = 0;
        remain = strtol(cl, &end, 10);
        if (end != cl) while (*end == ' ' || *end == '\t') end++;
        if (!isdigit((unsigned char)*cl) || errno == ERANGE || remain < 0 || *end != '\r') {
            free(buf); OS->conn_close(c); return KV_HTTP_BAD_FRAME;
        }
    }
    /* body 解码状态 */
    size_t pos = he; uint32_t last = OS->now_ms(); int ret = status;
    long chunk_left = 0; int cstate = 0;   /* 0 读块长 1 读数据 2 读块尾 CRLF */
    char lenline[24]; int ll = 0;
    bool cr = false, extension = false;
    if (audio && !chunked && remain == 0) goto done;
    while (1) {
        while (pos < len) {
            if (!chunked) {
                size_t k = len - pos; if (remain >= 0 && (long)k > remain) k = (size_t)remain;
                if (k) on_data((const char *)buf + pos, k, ud);
                pos += k; if (remain >= 0) { remain -= (long)k; if (!remain) goto done; }
                if (pos < len) pos = len;
            } else if (cstate == 0) {
                char ch = (char)buf[pos++];
                if (audio) {
                    if (cr) {
                        if (ch != '\n' || !ll) { ret = KV_HTTP_BAD_FRAME; goto done; }
                        lenline[ll] = 0; errno = 0; chunk_left = strtol(lenline, NULL, 16);
                        if (errno == ERANGE) { ret = KV_HTTP_BAD_FRAME; goto done; }
                        cstate = chunk_left ? 1 : 3; ll = 0; cr = extension = false;
                    } else if (ch == '\r') cr = true;
                    else if (ch == ';') extension = true;
                    else if (ch == '\n' || (!extension && (!isxdigit((unsigned char)ch) || ll >= (int)sizeof lenline - 1))) {
                        ret = KV_HTTP_BAD_FRAME; goto done;
                    } else if (!extension) lenline[ll++] = ch;
                } else if (ch == '\n') { lenline[ll] = 0; chunk_left = strtol(lenline, NULL, 16); ll = 0; if (chunk_left == 0) goto done; cstate = 1; }
                else if (ch != '\r' && ll < (int)sizeof lenline - 1) lenline[ll++] = ch;
            } else if (cstate == 1) {
                size_t k = len - pos; if ((long)k > chunk_left) k = (size_t)chunk_left;
                on_data((const char *)buf + pos, k, ud); pos += k; chunk_left -= (long)k;
                if (!chunk_left) cstate = 2;
            } else {
                char ch = (char)buf[pos++];
                if (!audio) { if (ch == '\n') cstate = 0; }
                else if (cr) {
                    if (ch != '\n') { ret = KV_HTTP_BAD_FRAME; goto done; }
                    cr = false;
                    if (cstate == 2) cstate = 0;
                    else if (!ll) goto done;    /* 最后一组 trailer 后的空行 */
                    else ll = 0;
                } else if (ch == '\r') cr = true;
                else if (cstate == 2 || ch == '\n') { ret = KV_HTTP_BAD_FRAME; goto done; }
                else ll = 1;  /* trailer 非空；不保存或输出内容 */
            }
        }
        pos = len = 0;
        if (abort && *abort) { ret = -3; break; }
        if (total_ms > 0 && (int)(OS->now_ms() - began) >= total_ms) { ret = -2; break; }
        if (!cap && !grow(&buf, &cap, 4096)) { ret = -1; break; }
        if (cap < 4096 && !grow(&buf, &cap, 4096)) { ret = -1; break; }
        int k = OS->conn_recv(c, buf, cap, 200);
        if (k < 0) {
            if (audio && (chunked || remain > 0 || k != KV_CONN_EOF)) ret = KV_HTTP_INCOMPLETE;
            break;  /* 关闭分隔的 body 正常结束；非音频 SSE 保留现有 [DONE] 检查。 */
        }
        if (k == 0) { if ((int)(OS->now_ms() - last) > timeout_ms) { ret = -2; break; } continue; }
        last = OS->now_ms(); len = (size_t)k;
    }
done:
    free(buf);
    OS->conn_close(c);
    return ret;
}

int kv_http_post_ex(const char *url, const char *headers, const void *body, size_t bl, int timeout_ms,
                    void (*on_data)(const char *d, size_t n, void *ud), void *ud, volatile bool *abort,
                    const char *want_hdr, char *hdr_out, size_t hcap)
{
    return http_post(url, headers, body, bl, timeout_ms, on_data, ud, abort, want_hdr, hdr_out, hcap, NULL, 0);
}
int kv_http_post_audio(const char *url, const char *headers, const void *body, size_t bl, int timeout_ms,
                       void (*on_data)(const char *d, size_t n, void *ud), void *ud, volatile bool *abort,
                       kv_http_audio_t *info)
{
    return http_post(url, headers, body, bl, timeout_ms, on_data, ud, abort, NULL, NULL, 0, info, 0);
}

static void count_pcm(const char *d, size_t n, void *ud)
{
    (void)d;
    size_t *written = ud;
    *written += n;
}
int kv_http_probe_pcm(const char *url, const char *headers, const void *body, size_t bl, int timeout_ms,
                      int total_ms, kv_http_audio_t *info, size_t *received)
{
    *received = 0;
    return http_post(url, headers, body, bl, timeout_ms, count_pcm, received, NULL, NULL, NULL, 0, info, total_ms);
}
