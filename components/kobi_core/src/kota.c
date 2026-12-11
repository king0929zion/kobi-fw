/* r4.2 正式 OTA 清单与验签，见 kota.h / docs/OTA-r4.2.md */
#include "kota.h"
#include "kobi_r3.h"
#include "cJSON.h"
#include "mbedtls/pk.h"
#include "mbedtls/rsa.h"
#include "mbedtls/sha256.h"
#include "mbedtls/base64.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>

static void cpy(char *d, size_t n, const char *s) { snprintf(d, n, "%s", s ? s : ""); }
static const char *gs(const cJSON *o, const char *k) { const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k); return cJSON_IsString(v) ? v->valuestring : NULL; }
bool kota_parse(const char *json, kota_manifest_t *m)
{
    memset(m, 0, sizeof *m);
    cJSON *o = json ? cJSON_Parse(json) : NULL;
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); return false; }
    const cJSON *sv = cJSON_GetObjectItemCaseSensitive(o, "sigv"), *sz = cJSON_GetObjectItemCaseSensitive(o, "size"), *sc = cJSON_GetObjectItemCaseSensitive(o, "secureVersion");
    m->sigv = cJSON_IsNumber(sv) ? sv->valueint : 1;
    bool ok = gs(o, "board") && gs(o, "version") && gs(o, "sha256") && gs(o, "url") && cJSON_IsNumber(sz) && sz->valuedouble > 0 && sz->valuedouble < 4294967295.0;
    if (ok) {
        cpy(m->board, sizeof m->board, gs(o, "board")); cpy(m->version, sizeof m->version, gs(o, "version"));
        cpy(m->sha256, sizeof m->sha256, gs(o, "sha256")); cpy(m->url, sizeof m->url, gs(o, "url"));
        cpy(m->channel, sizeof m->channel, gs(o, "channel") ? gs(o, "channel") : "stable"); cpy(m->ptab, sizeof m->ptab, gs(o, "ptab"));
        cpy(m->notes, sizeof m->notes, gs(o, "notes"));
        m->size = (uint32_t)sz->valuedouble; m->secure_ver = cJSON_IsNumber(sc) && sc->valuedouble >= 0 ? (uint32_t)sc->valuedouble : 0;
        const cJSON *a = cJSON_GetObjectItemCaseSensitive(o, "sigs"), *it;
        cJSON_ArrayForEach(it, a) {
            if (m->nsig >= KOTA_SIG_MAX) break;
            const char *al = gs(it, "alg"), *sg = gs(it, "sig");
            if (!al || !sg || strlen(sg) >= sizeof m->sig[0].sig) continue;
            cpy(m->sig[m->nsig].alg, sizeof m->sig[0].alg, al); cpy(m->sig[m->nsig].kid, sizeof m->sig[0].kid, gs(it, "kid")); cpy(m->sig[m->nsig].sig, sizeof m->sig[0].sig, sg);
            m->nsig++;
        }
        const cJSON *r = cJSON_GetObjectItemCaseSensitive(o, "res");
        if (cJSON_IsObject(r)) {
            const cJSON *rv = cJSON_GetObjectItemCaseSensitive(r, "version"), *rs = cJSON_GetObjectItemCaseSensitive(r, "size");
            if (cJSON_IsNumber(rv) && cJSON_IsNumber(rs) && gs(r, "sha256")) { m->has_res = true; m->res_ver = (uint32_t)rv->valuedouble; m->res_size = (uint32_t)rs->valuedouble; cpy(m->res_sha256, sizeof m->res_sha256, gs(r, "sha256")); }
        }
    }
    cJSON_Delete(o);
    return ok;
}
int kota_message(const kota_manifest_t *m, char *out, size_t cap)
{
    return snprintf(out, cap, "%s|%s|%u|%u|%s|%s|%s", m->board, m->version, (unsigned)m->secure_ver, (unsigned)m->size, m->sha256, m->channel, m->ptab);
}
const char *kota_check(const kota_manifest_t *m, const char *board, const char *cur, uint32_t cur_secure, const char *ptab, uint32_t part, bool allow_http, bool *no_update)
{
    if (no_update) *no_update = false;
    if (m->sigv != 2) return "更新清单版本不支持（需要 sigv 2）";
    if (strcmp(m->board, board)) return "板型不匹配";
    if (strcmp(m->ptab, ptab)) return "分区表不同：这一版需要用 USB 刷写";
    if (m->secure_ver < cur_secure) return "安全版本低于本机，已拒绝（防降级）";
    if (ota_ver_cmp(m->version, cur) <= 0) { if (no_update) *no_update = true; return "已是最新版本"; }
    if (!m->size || m->size > part) return "镜像大小不合理";
    if (strlen(m->sha256) != 64) return "缺少镜像哈希";
    for (int i = 0; i < 64; i++) if (!isxdigit((unsigned char)m->sha256[i])) return "镜像哈希格式错误";
    if (!m->nsig) return "缺少签名";
    if (strncmp(m->url, "https://", 8) && !(allow_http && !strncmp(m->url, "http://", 7))) return "下载地址必须是 HTTPS";
    return NULL;
}
bool kota_verify_one(const char *alg, const char *pem, size_t plen, const char *msg, size_t mlen, const char *sig_b64)
{
    uint8_t sig[512]; size_t sl = 0;
    if (mbedtls_base64_decode(sig, sizeof sig, &sl, (const unsigned char *)sig_b64, strlen(sig_b64)) != 0 || !sl) return false;
    uint8_t h[32]; mbedtls_sha256((const unsigned char *)msg, mlen, h, 0);
    mbedtls_pk_context pk; mbedtls_pk_init(&pk);
    /* mbedtls 要求 PEM 以 0 结尾且长度含结尾 0 */
    char *p = (char *)malloc(plen + 1); if (!p) return false; memcpy(p, pem, plen); p[plen] = 0;
    bool ok = false;
    if (mbedtls_pk_parse_public_key(&pk, (const unsigned char *)p, strlen(p) + 1) == 0) {
        if (!strcmp(alg, "rsa-pss-3072") && mbedtls_pk_get_type(&pk) == MBEDTLS_PK_RSA && mbedtls_pk_get_bitlen(&pk) == 3072) {
            mbedtls_pk_rsassa_pss_options o = {.mgf1_hash_id = MBEDTLS_MD_SHA256, .expected_salt_len = 32};
            ok = mbedtls_pk_verify_ext(MBEDTLS_PK_RSASSA_PSS, &o, &pk, MBEDTLS_MD_SHA256, h, 32, sig, sl) == 0;
        } else if (!strcmp(alg, "ecdsa-p256") && mbedtls_pk_get_type(&pk) == MBEDTLS_PK_ECKEY) {
            ok = mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, h, 32, sig, sl) == 0;
        }
    }
    mbedtls_pk_free(&pk); free(p);
    return ok;
}
int kota_verify(const kota_manifest_t *m, const char *rp, size_t rl, const char *dp, size_t dl)
{
    char msg[512]; int n = kota_message(m, msg, sizeof msg); if (n <= 0 || n >= (int)sizeof msg) return KOTA_KEY_NONE;
    for (int i = 0; i < m->nsig; i++) if (rp && !strcmp(m->sig[i].alg, "rsa-pss-3072") && kota_verify_one("rsa-pss-3072", rp, rl, msg, (size_t)n, m->sig[i].sig)) return KOTA_KEY_RELEASE;
    for (int i = 0; i < m->nsig; i++) if (dp && !strcmp(m->sig[i].alg, "ecdsa-p256") && kota_verify_one("ecdsa-p256", dp, dl, msg, (size_t)n, m->sig[i].sig)) return KOTA_KEY_DEV;
    return KOTA_KEY_NONE;
}
bool kota_key_fp(const char *pem, size_t plen, char out[65])
{
    mbedtls_pk_context pk; mbedtls_pk_init(&pk);
    char *p = (char *)malloc(plen + 1); if (!p) return false; memcpy(p, pem, plen); p[plen] = 0;
    bool ok = false; uint8_t der[600];
    if (mbedtls_pk_parse_public_key(&pk, (const unsigned char *)p, strlen(p) + 1) == 0) {
        int n = mbedtls_pk_write_pubkey_der(&pk, der, sizeof der);   /* 写在缓冲末尾 */
        if (n > 0) { uint8_t h[32]; mbedtls_sha256(der + sizeof der - n, (size_t)n, h, 0); for (int i = 0; i < 32; i++) sprintf(out + i * 2, "%02x", h[i]); out[64] = 0; ok = true; }
    }
    mbedtls_pk_free(&pk); free(p);
    return ok;
}
