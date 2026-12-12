/* Kobi OS r4.2 正式 OTA：更新清单（manifest v2）解析、检查与验签（纯逻辑 + mbedtls，主机可测）。
 * 清单格式与签名内容见 docs/OTA.md；生成工具 tools/make_ota_release.py。
 * 信任（过渡版，SECURITY-ROADMAP §4 第 2 步）：
 *   - 正式密钥 RSA-3072（RSA-PSS / SHA-256 / salt 32），签 v2 内容  board|version|secureVersion|size|sha256|channel|ptab
 *   - 开发密钥 ECDSA-P256（main/ota_pub.pem，不换），也接受签同一 v2 内容（仅供开发测试，下一版 r4.3 起拒绝）
 *   - 旧格式（v1：board|version|size|sha256，ECDSA 开发密钥）只用于 App 直推（/api/v1/ota/begin 未带 sigv 时） */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
#define KOTA_SIG_MAX 3
typedef struct {
    int sigv;                          /* 2（v1 清单不再通过拉取通道接受） */
    char board[40], version[16], channel[16], ptab[16], sha256[65], url[256], notes[160];
    uint32_t size, secure_ver;
    int nsig;
    struct { char alg[20]; char kid[20]; char sig[600]; } sig[KOTA_SIG_MAX];
    bool has_res; uint32_t res_ver, res_size; char res_sha256[65];
} kota_manifest_t;
bool kota_parse(const char *json, kota_manifest_t *m);
/* 签名内容（v2）写进 out，返回长度 */
int  kota_message(const kota_manifest_t *m, char *out, size_t cap);
/* 元数据检查：NULL = 通过；否则一句中文原因。*no_update=true 表示「已是最新」（不是错误） */
const char *kota_check(const kota_manifest_t *m, const char *board, const char *cur_ver, uint32_t cur_secure, const char *ptab, uint32_t part_size, bool allow_http, bool *no_update);
/* 验签：任一签名用对应公钥验过即通过。返回 1 正式密钥、2 开发密钥、0 失败 */
enum { KOTA_KEY_NONE = 0, KOTA_KEY_RELEASE = 1, KOTA_KEY_DEV = 2 };
int  kota_verify(const kota_manifest_t *m, const char *release_pem, size_t rlen, const char *dev_pem, size_t dlen);
/* r4.3：拉取通道的密钥策略。release_only = true（Kconfig KOBI_OTA_PULL_RELEASE_ONLY）时只认正式 RSA-3072，开发 ECDSA 拒绝；
 * false（r4.3 默认，与 r4.2 相同）两者都认，开发签名在界面标出。NULL = 接受，否则一句中文原因。理由见 docs/OTA.md §5 */
const char *kota_key_policy(int key, bool release_only);
/* 通用：公钥 PEM 对 msg 验签（alg = "rsa-pss-3072" / "ecdsa-p256"），sig 为 Base64 */
bool kota_verify_one(const char *alg, const char *pem, size_t plen, const char *msg, size_t mlen, const char *sig_b64);
/* 公钥指纹：DER SubjectPublicKeyInfo 的 SHA-256 十六进制（前 16 位作 kid） */
bool kota_key_fp(const char *pem, size_t plen, char out[65]);
/* 分区表核对：把设备实际的分区布局（esp_partition 枚举结果）对照本固件期望的 r4.2 布局，
 * 完全一致返回 KOBI_PTAB_ID（"kobi-pt-r431"），否则返回 "unknown"（清单 ptab 永远对不上 → 拒绝 OTA，提示 USB 刷写） */
typedef struct { const char *label; uint32_t addr, size; } kota_part_t;
const char *kota_ptab_id(const kota_part_t *parts, int n);
/* 下载流校验：边收边算 SHA-256，超长立即拒绝；结束时核对长度与哈希。错误返回一句中文原因，NULL = 通过 */
typedef struct { uint32_t want, got; uint8_t sha[32]; void *ctx; } kota_dl_t;
const char *kota_dl_begin(kota_dl_t *d, const kota_manifest_t *m);
const char *kota_dl_feed(kota_dl_t *d, const void *buf, size_t n);
const char *kota_dl_end(kota_dl_t *d);                 /* 总会释放内部上下文 */
void kota_dl_abort(kota_dl_t *d);
#ifdef __cplusplus
}
#endif
