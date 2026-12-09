/* 协议 v1 用到的密码学：SHA-256、HMAC、PBKDF2、base64、ks1 封装（API.md §2.4）。纯 C，主机与设备共用。 */
#include "kapi.h"
#include "kobi_r3.h"
#include <string.h>
#include <stdlib.h>

typedef struct { uint32_t h[8]; uint8_t b[64]; uint64_t n; size_t bl; } sha_t;
static const uint32_t K[64] = {
 0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
 0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
 0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
 0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
#define RR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void blk(sha_t *s, const uint8_t *p)
{
    uint32_t w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) { uint32_t s0 = RR(w[i - 15], 7) ^ RR(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = RR(w[i - 2], 17) ^ RR(w[i - 2], 19) ^ (w[i - 2] >> 10); w[i] = w[i - 16] + s0 + w[i - 7] + s1; }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (RR(e, 6) ^ RR(e, 11) ^ RR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (RR(a, 2) ^ RR(a, 13) ^ RR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}
static void sinit(sha_t *s) { static const uint32_t H0[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19}; memcpy(s->h, H0, 32); s->n = 0; s->bl = 0; }
static void supd(sha_t *s, const void *d, size_t n)
{
    const uint8_t *p = d; s->n += n;
    while (n) { size_t k = 64 - s->bl; if (k > n) k = n; memcpy(s->b + s->bl, p, k); s->bl += k; p += k; n -= k; if (s->bl == 64) { blk(s, s->b); s->bl = 0; } }
}
static void sfin(sha_t *s, uint8_t out[32])
{
    uint64_t bits = s->n * 8; uint8_t pad = 0x80, z = 0;
    supd(s, &pad, 1); while (s->bl != 56) supd(s, &z, 1);
    uint8_t L[8]; for (int i = 0; i < 8; i++) L[i] = (uint8_t)(bits >> (56 - 8 * i)); supd(s, L, 8);
    for (int i = 0; i < 8; i++) { out[4 * i] = s->h[i] >> 24; out[4 * i + 1] = s->h[i] >> 16; out[4 * i + 2] = s->h[i] >> 8; out[4 * i + 3] = s->h[i]; }
}
void kc_sha256(const void *d, size_t n, uint8_t out[32]) { sha_t s; sinit(&s); supd(&s, d, n); sfin(&s, out); }
typedef struct { sha_t i, o; } hm_t;
static void hm_init(hm_t *m, const uint8_t *key, size_t kn)
{
    uint8_t k[64] = {0}, ip[64], op[64];
    if (kn > 64) kc_sha256(key, kn, k); else memcpy(k, key, kn);
    for (int i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5c; }
    sinit(&m->i); supd(&m->i, ip, 64); sinit(&m->o); supd(&m->o, op, 64);
}
static void hm_fin(hm_t *m, uint8_t out[32]) { uint8_t t[32]; sfin(&m->i, t); supd(&m->o, t, 32); sfin(&m->o, out); }
void kc_hmac(const uint8_t *key, size_t kn, const void *d, size_t n, uint8_t out[32]) { hm_t m; hm_init(&m, key, kn); supd(&m.i, d, n); hm_fin(&m, out); }
void kc_pbkdf2(const char *pw, const uint8_t *salt, size_t sn, int iters, uint8_t out[32])
{
    hm_t base; hm_init(&base, (const uint8_t *)pw, strlen(pw));
    uint8_t u[32], t[32]; hm_t m = base; supd(&m.i, salt, sn); uint8_t one[4] = {0, 0, 0, 1}; supd(&m.i, one, 4); hm_fin(&m, u);
    memcpy(t, u, 32);
    for (int i = 1; i < iters; i++) { m = base; supd(&m.i, u, 32); hm_fin(&m, u); for (int j = 0; j < 32; j++) t[j] ^= u[j]; }
    memcpy(out, t, 32);
}
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const char B64U[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
int kc_b64enc(const uint8_t *in, size_t n, char *out, size_t cap, bool url)
{
    const char *T = url ? B64U : B64; size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        char c[4] = {T[v >> 18 & 63], T[v >> 12 & 63], i + 1 < n ? T[v >> 6 & 63] : '=', i + 2 < n ? T[v & 63] : '='};
        for (int k = 0; k < 4; k++) { if (url && c[k] == '=') continue; if (o + 1 >= cap) return -1; out[o++] = c[k]; }
    }
    if (o >= cap) return -1;
    out[o] = 0; return (int)o;
}
static int b64v(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A'; if (c >= 'a' && c <= 'z') return c - 'a' + 26; if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62; if (c == '/' || c == '_') return 63; return -1;
}
/* r4.1（评审 §4「严格检查封装解码」）：严格 Base64 —— 只认字母表内字符；'=' 只能在末尾且最多 2 个，带 '=' 时总长必须是 4 的倍数且个数与余数相符；
 * 余数为 1 的长度、末尾多出的非零位（非规范编码）一律拒绝（返回 -1）。标准（+/）与 URL 安全（-_）两种字母表都认，带不带 '=' 都认。 */
int kc_b64dec(const char *in, uint8_t *out, size_t cap)
{
    if (!in) return -1;
    size_t n = strlen(in), pad = 0;
    while (n && in[n - 1] == '=' && pad < 3) { n--; pad++; }
    if (pad > 2) return -1;
    if (n % 4 == 1) return -1;
    if (pad && ((n + pad) % 4 || pad != (4 - n % 4) % 4)) return -1;
    uint32_t acc = 0; int bits = 0; size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        int v = b64v(in[i]); if (v < 0) return -1;   /* 含中间的 '='、空白、换行 */
        acc = acc << 6 | (uint32_t)v; bits += 6;
        if (bits >= 8) { bits -= 8; if (o >= cap) return -1; out[o++] = (uint8_t)(acc >> bits); }
    }
    if (bits && (acc & ((1u << bits) - 1))) return -1;   /* 非规范：剩余位必须为 0 */
    return (int)o;
}
static void ks(const uint8_t key[32], const uint8_t n12[12], uint8_t *buf, size_t len)
{
    uint8_t ke[32]; kc_hmac(key, 32, "kobi-enc", 8, ke);
    for (uint32_t i = 0; i * 32 < len; i++) {
        uint8_t m[16], blk_[32]; memcpy(m, n12, 12); m[12] = i >> 24; m[13] = i >> 16; m[14] = i >> 8; m[15] = i;
        kc_hmac(ke, 32, m, 16, blk_);
        for (size_t j = 0; j < 32 && i * 32 + j < len; j++) buf[i * 32 + j] ^= blk_[j];
    }
}
static void tag(const uint8_t key[32], const uint8_t n12[12], const uint8_t *c, size_t len, uint8_t out[32])
{
    uint8_t km[32]; kc_hmac(key, 32, "kobi-mac", 8, km);
    hm_t m; hm_init(&m, km, 32); supd(&m.i, n12, 12); supd(&m.i, c, len); hm_fin(&m, out);
}
extern void kapi_rand(uint8_t *b, size_t n);
cJSON *kc_seal(const uint8_t key[32], const char *text)
{
    size_t n = strlen(text); uint8_t nonce[12], t[32]; kapi_rand(nonce, 12);
    uint8_t *c = malloc(n + 1); memcpy(c, text, n); ks(key, nonce, c, n); tag(key, nonce, c, n, t);
    char *bc = malloc(n * 4 / 3 + 8), bn[24], bt[32];
    kc_b64enc(c, n, bc, n * 4 / 3 + 8, false); kc_b64enc(nonce, 12, bn, sizeof bn, false); kc_b64enc(t, 16, bt, sizeof bt, false);
    cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "alg", "ks1"); cJSON_AddStringToObject(o, "n", bn); cJSON_AddStringToObject(o, "c", bc); cJSON_AddStringToObject(o, "t", bt);
    free(c); free(bc); return o;
}
char *kc_unseal(const uint8_t key[32], const cJSON *s)
{
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(s, "alg"), *n = cJSON_GetObjectItemCaseSensitive(s, "n"), *c = cJSON_GetObjectItemCaseSensitive(s, "c"), *t = cJSON_GetObjectItemCaseSensitive(s, "t");
    if (!cJSON_IsString(a) || strcmp(a->valuestring, "ks1") || !cJSON_IsString(n) || !cJSON_IsString(c) || !cJSON_IsString(t)) return NULL;
    uint8_t nn[16], tt[20], tc[32]; size_t cl = strlen(c->valuestring);
    if (kc_b64dec(n->valuestring, nn, sizeof nn) != 12 || kc_b64dec(t->valuestring, tt, sizeof tt) != 16) return NULL;
    uint8_t *cb = malloc(cl + 1); int len = kc_b64dec(c->valuestring, cb, cl + 1);
    if (len < 0) { free(cb); return NULL; }
    tag(key, nn, cb, (size_t)len, tc);
    uint8_t diff = 0; for (int i = 0; i < 16; i++) diff |= tc[i] ^ tt[i];
    if (diff) { free(cb); return NULL; }
    ks(key, nn, cb, (size_t)len); cb[len] = 0;
    if (memchr(cb, 0, (size_t)len)) { free(cb); return NULL; }
    return (char *)cb;
}
uint32_t kc_crc32(uint32_t crc, const void *d, size_t n) { return crc32_buf(crc, d, n); }
