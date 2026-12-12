/* r4.2 正式 OTA 主机测试：kota（清单 v2 解析 / 元数据检查 / RSA-PSS-3072 + ECDSA 验签 / 分区表核对 / 下载流哈希）
 * + r4.1 健康确认（回滚判定）。夹具由 tests/gen_ota_fixtures.py 每次新生成（一次性测试密钥，不入库）。
 * 用法：test_ota <夹具目录>   用例名带「签名正确 / 签名错误 / 降级 / HTTP / 分区表 / 哈希 / 回滚」 */
#include "kota.h"
#include "kobi_r3.h"
#include "kobi_r41.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int passes, fails; static const char *g_case = "";
#define CHECK(c, ...) do { if (c) passes++; else { fails++; printf("  ✗ [%s] ", g_case); printf(__VA_ARGS__); printf("  (%s:%d)\n", __FILE__, __LINE__); } } while (0)
#define CASE(n) do { g_case = n; printf("· %s\n", n); } while (0)

static const char *DIR_;
static char *slurp(const char *name, size_t *n)
{
    char p[512]; snprintf(p, sizeof p, "%s/%s", DIR_, name);
    FILE *f = fopen(p, "rb"); if (!f) { printf("缺夹具 %s\n", p); exit(2); }
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)l + 1); if (fread(b, 1, (size_t)l, f) != (size_t)l) exit(2); b[l] = 0; fclose(f);
    if (n) *n = (size_t)l; return b;
}
static char *REL, *DEV, *OTHER, *RSA2K, *REAL_REL; static size_t RELn, DEVn, OTHERn, RSA2Kn, REAL_RELn;
#define PART 0x520000u   /* r4.3.1 应用分区 */
#define BOARD KOBI_BOARD_ID
/* 设备上的完整判定顺序（与 hal_esp_net.c ota_meta_got 相同）：解析 → 检查 → 验签。返回 0 通过；1 无更新；-1 拒绝 */
static int decide(const char *file, int *key, const char **why)
{
    char *j = slurp(file, NULL); kota_manifest_t m; int r;
    *key = 0; *why = NULL;
    if (!kota_parse(j, &m)) { *why = "parse"; free(j); return -1; }
    bool none = false;
    const char *e = kota_check(&m, BOARD, KOBI_FW_VERSION, KOBI_SECURE_VERSION, KOBI_PTAB_ID, PART, false, &none);
    if (e) { *why = e; free(j); return none ? 1 : -1; }
    *key = kota_verify(&m, REL, RELn, DEV, DEVn);
    r = *key ? 0 : -1; if (!*key) *why = "签名校验失败";
    free(j); return r;
}

int main(int argc, char **argv)
{
    DIR_ = argc > 1 ? argv[1] : "build-host/ota";
    REL = slurp("rel_pub.pem", &RELn); DEV = slurp("dev_pub.pem", &DEVn); OTHER = slurp("other_pub.pem", &OTHERn); RSA2K = slurp("rsa2k_pub.pem", &RSA2Kn);
    { char p[512]; snprintf(p, sizeof p, "%s", argc > 2 ? argv[2] : "main/ota_pub_release.pem"); FILE *f = fopen(p, "rb");
      if (!f) { printf("缺正式公钥 %s\n", p); return 2; } REAL_REL = malloc(4096); REAL_RELn = fread(REAL_REL, 1, 4095, f); REAL_REL[REAL_RELn] = 0; fclose(f); }
    int key; const char *why;

    CASE("签名正确 · 正式密钥 RSA-3072 PSS");
    CHECK(decide("m_rel.json", &key, &why) == 0 && key == KOTA_KEY_RELEASE, "key=%d why=%s", key, why ? why : "");
    CASE("签名正确 · 开发密钥 ECDSA-P256（过渡期接受，标记为开发签名）");
    CHECK(decide("m_dev.json", &key, &why) == 0 && key == KOTA_KEY_DEV, "key=%d", key);
    CASE("签名正确 · 双签名时优先认正式密钥");
    CHECK(decide("m_both.json", &key, &why) == 0 && key == KOTA_KEY_RELEASE, "key=%d", key);
    CASE("r4.3 拉取通道密钥策略（KOBI_OTA_PULL_RELEASE_ONLY）");
    CHECK(kota_key_policy(KOTA_KEY_RELEASE, false) == NULL && kota_key_policy(KOTA_KEY_RELEASE, true) == NULL, "正式签名两种模式都接受");
    CHECK(kota_key_policy(KOTA_KEY_DEV, false) == NULL, "默认（双认）接受开发签名");
    { const char *w = kota_key_policy(KOTA_KEY_DEV, true); CHECK(w && strstr(w, "开发签名"), "只认正式：开发签名拒绝 [%s]", w ? w : ""); }
    CHECK(kota_key_policy(KOTA_KEY_NONE, false) && kota_key_policy(KOTA_KEY_NONE, true), "验签失败两种模式都拒绝");
    CHECK(decide("m_dev.json", &key, &why) == 0 && kota_key_policy(key, true) != NULL, "开发签名清单在只认正式模式下被拒");
    CHECK(decide("m_both.json", &key, &why) == 0 && kota_key_policy(key, true) == NULL, "双签名清单在只认正式模式下接受");

    CASE("签名错误 · 其它 RSA-3072 密钥签的");
    CHECK(decide("m_other.json", &key, &why) == -1 && key == 0, "key=%d", key);
    CASE("签名错误 · 没有签名");
    CHECK(decide("m_none.json", &key, &why) == -1 && why && strstr(why, "缺少签名"), "why=%s", why ? why : "");
    CASE("签名错误 · 签名字节被改");
    CHECK(decide("m_badsig.json", &key, &why) == -1, "badsig 通过了");
    CASE("签名错误 · 正式签名冒充 ecdsa-p256 算法名");
    CHECK(decide("m_algswap.json", &key, &why) == -1, "algswap 通过了");
    static const char *const TAMPER[] = {"m_tamper_ver.json", "m_tamper_sha.json", "m_tamper_size.json", "m_tamper_chan.json"};
    for (int i = 0; i < 4; i++) { CASE(TAMPER[i]); CHECK(decide(TAMPER[i], &key, &why) == -1 && key == 0, "%s 签名后改字段仍通过 key=%d", TAMPER[i], key); }
    CASE("签名错误 · 签名后改 ptab（先被分区表检查拒绝；改回本机 ptab 后验签也失败）");
    { char *j = slurp("m_tamper_ptab.json", NULL); kota_manifest_t m; kota_parse(j, &m); free(j);
      CHECK(kota_check(&m, BOARD, KOBI_FW_VERSION, KOBI_SECURE_VERSION, KOBI_PTAB_ID, PART, false, NULL) != NULL, "ptab 不符没拒绝");
      CHECK(kota_verify(&m, REL, RELn, DEV, DEVn) == KOTA_KEY_NONE, "篡改 ptab 验签通过"); }
    CASE("签名错误 · 仓库里的真正式公钥不认一次性测试密钥的签名");
    { char *j = slurp("m_rel.json", NULL); kota_manifest_t m; kota_parse(j, &m); free(j);
      CHECK(kota_verify(&m, REAL_REL, REAL_RELn, NULL, 0) == KOTA_KEY_NONE, "真公钥认了测试签名"); }
    CASE("签名错误 · RSA-2048 公钥当正式密钥（位数不符一律拒绝）");
    { char *j = slurp("m_rel.json", NULL); kota_manifest_t m; kota_parse(j, &m); free(j);
      char msg[512]; int n = kota_message(&m, msg, sizeof msg);
      CHECK(!kota_verify_one("rsa-pss-3072", RSA2K, RSA2Kn, msg, (size_t)n, m.sig[0].sig), "2048 位被接受");
      CHECK(kota_verify_one("rsa-pss-3072", REL, RELn, msg, (size_t)n, m.sig[0].sig), "verify_one 正例失败");
      CHECK(!kota_verify_one("rsa-pss-3072", REL, RELn, msg, (size_t)n, "!!!notbase64"), "坏 base64 被接受");
      CHECK(!kota_verify_one("rsa-pss-3072", "garbage", 7, msg, (size_t)n, m.sig[0].sig), "坏 PEM 被接受"); }

    CASE("防降级 · 更旧版本 r4.2 → 不安装（已是最新）");
    CHECK(decide("m_old.json", &key, &why) == 1, "old r=%s", why ? why : "");
    CASE("防降级 · 同版本 r4.3 → 已是最新");
    CHECK(decide("m_same.json", &key, &why) == 1, "same");
    CASE("防降级 · secureVersion 低于本机 → 拒绝（不是「已是最新」）");
    CHECK(decide("m_secure0.json", &key, &why) == -1 && why && strstr(why, "防降级"), "why=%s", why ? why : "");
    CASE("防降级 · 版本号比较 r10 > r9、r4.10 > r4.9");
    CHECK(ota_ver_cmp("r10", "r9") > 0 && ota_ver_cmp("r4.10", "r4.9") > 0 && ota_ver_cmp("r4.2", "r4.2") == 0 && ota_ver_cmp("r4.1", "r4.2") < 0, "ver_cmp");

    CASE("HTTP 拒绝 · http:// 下载地址");
    CHECK(decide("m_http.json", &key, &why) == -1 && why && strstr(why, "HTTPS"), "why=%s", why ? why : "");
    CASE("HTTP 拒绝 · ftp:// 下载地址");
    CHECK(decide("m_ftp.json", &key, &why) == -1, "ftp");
    CASE("HTTP 拒绝 · allow_http 只在显式打开时放行（设备固定传 false）");
    { char *j = slurp("m_http.json", NULL); kota_manifest_t m; kota_parse(j, &m); free(j);
      CHECK(kota_check(&m, BOARD, KOBI_FW_VERSION, KOBI_SECURE_VERSION, KOBI_PTAB_ID, PART, true, NULL) == NULL, "allow_http=true 仍拒绝"); }

    CASE("分区表不符 · 清单 ptab=kobi-pt-r41");
    CHECK(decide("m_ptab.json", &key, &why) == -1 && why && strstr(why, "分区表"), "why=%s", why ? why : "");
    CASE("分区表核对 · r4.3.1 布局 → kobi-pt-r431");
    { kota_part_t P[] = {{"nvs", 0x9000, 0x6000}, {"otadata", 0xF000, 0x2000}, {"phy_init", 0x11000, 0x1000}, {"coredump", 0x12000, 0xE000},
                         {"ota_0", 0x20000, 0x520000}, {"ota_1", 0x540000, 0x520000}, {"res", 0xA60000, 0x5A0000}, {"storage", 0x1420000, 0xBE0000}};
      CHECK(!strcmp(kota_ptab_id(P, 8), KOBI_PTAB_ID) && !strcmp(KOBI_PTAB_ID, "kobi-pt-r431"), "r431 布局识别为 %s", kota_ptab_id(P, 8)); }
    CASE("分区表核对 · r4.2/r4.3 布局（res 跨 16 MiB）→ unknown → 不能 OTA 到 r4.3.1");
    { kota_part_t P[] = {{"nvs", 0x9000, 0x6000}, {"otadata", 0xF000, 0x2000}, {"phy_init", 0x11000, 0x1000}, {"coredump", 0x12000, 0xE000},
                         {"ota_0", 0x20000, 7u << 20}, {"ota_1", 0x720000, 7u << 20}, {"res", 0xE20000, 6u << 20}, {"storage", 0x1420000, 0xBE0000}};
      CHECK(!strcmp(kota_ptab_id(P, 8), "unknown"), "r42 布局识别为 %s", kota_ptab_id(P, 8)); }
    CASE("分区表核对 · r4.1 布局（10M+10M，无 res）→ unknown → 清单必然不符");
    { kota_part_t P[] = {{"nvs", 0x9000, 0x6000}, {"otadata", 0xF000, 0x2000}, {"phy_init", 0x11000, 0x1000}, {"coredump", 0x12000, 0xE000},
                         {"ota_0", 0x20000, 10u << 20}, {"ota_1", 0xA20000, 10u << 20}, {"storage", 0x1420000, 0xBE0000}};
      const char *id = kota_ptab_id(P, 7); CHECK(!strcmp(id, "unknown"), "r41 布局识别为 %s", id);
      char *j = slurp("m_rel.json", NULL); kota_manifest_t m; kota_parse(j, &m); free(j);
      CHECK(kota_check(&m, BOARD, "r4.1", 0, id, PART, false, NULL) != NULL, "r41 分区表竟可 OTA"); }
    CASE("分区表核对 · res 分区地址偏 4 KB → unknown");
    { kota_part_t P[] = {{"nvs", 0x9000, 0x6000}, {"otadata", 0xF000, 0x2000}, {"ota_0", 0x20000, 0x520000}, {"ota_1", 0x540000, 0x520000}, {"res", 0xA61000, 0x5A0000}, {"storage", 0x1420000, 0xBE0000}};
      CHECK(!strcmp(kota_ptab_id(P, 6), "unknown"), "偏移未发现"); }
    CASE("板型不符 / 超过分区大小 / v1 清单 / 坏 JSON");
    CHECK(decide("m_board.json", &key, &why) == -1 && why && strstr(why, "板型"), "board why=%s", why ? why : "");
    CHECK(decide("m_big.json", &key, &why) == -1 && why && strstr(why, "大小"), "big why=%s", why ? why : "");
    CHECK(decide("m_v1.json", &key, &why) == -1 && why && strstr(why, "sigv"), "v1 why=%s", why ? why : "");
    { kota_manifest_t m; CHECK(!kota_parse("{not json", &m) && !kota_parse(NULL, &m) && !kota_parse("{\"sigv\":2}", &m), "坏 JSON 被接受"); }

    CASE("哈希 · 正确镜像流式校验通过（分块大小不一）");
    size_t iml; char *img = slurp("app.bin", &iml);
    { char *j = slurp("m_rel.json", NULL); kota_manifest_t m; kota_parse(j, &m); free(j);
      kota_dl_t d; CHECK(kota_dl_begin(&d, &m) == NULL, "begin");
      size_t off = 0, step = 1; const char *e = NULL;
      while (off < iml && !e) { size_t n = step < iml - off ? step : iml - off; e = kota_dl_feed(&d, img + off, n); off += n; step = step * 3 + 7; }
      CHECK(!e && kota_dl_end(&d) == NULL, "正确镜像被拒 %s", e ? e : "");
    CASE("哈希不符 · 镜像中间翻 1 位");
      img[iml / 2] ^= 1; kota_dl_begin(&d, &m); kota_dl_feed(&d, img, iml); const char *r = kota_dl_end(&d);
      CHECK(r && strstr(r, "哈希不符"), "r=%s", r ? r : "(null)"); img[iml / 2] ^= 1;
    CASE("哈希不符 · 比清单长 → 立即拒绝（不写超出部分）");
      kota_dl_begin(&d, &m); kota_dl_feed(&d, img, iml); r = kota_dl_feed(&d, "x", 1);
      CHECK(r && strstr(r, "大小"), "oversize r=%s", r ? r : "(null)"); kota_dl_abort(&d);
    CASE("哈希不符 · 下载中断（短 1 字节）");
      kota_dl_begin(&d, &m); kota_dl_feed(&d, img, iml - 1); r = kota_dl_end(&d);
      CHECK(r && strstr(r, "中断"), "short r=%s", r ? r : "(null)");
      CHECK(kota_dl_end(&d) != NULL && kota_dl_feed(&d, img, 1) != NULL, "结束后仍可喂数据"); }
    CASE("哈希 · 清单哈希格式错误");
    { kota_manifest_t m; memset(&m, 0, sizeof m); m.size = 10; snprintf(m.sha256, sizeof m.sha256, "%064d", 0); m.sha256[5] = 'g'; kota_dl_t d;
      CHECK(kota_dl_begin(&d, &m) != NULL, "非十六进制哈希被接受"); }
    free(img);

    CASE("回滚 · 新版本界面无响应 → 不确认并重启（引导程序回到旧版本）");
    { hh_in_t in = {.ui_age_ms = 6000, .data_mounted = true, .data_rw_ok = true, .imu_ok = true, .env_ok = true, .rtc_ok = true, .audio_ok = true}; hh_out_t o;
      ota_health_decide(&in, &o); CHECK(!o.confirm && o.reboot, "ui 卡死 confirm=%d reboot=%d", o.confirm, o.reboot); }
    CASE("回滚 · 数据分区不可写 → 不确认（下次复位回滚）");
    { hh_in_t in = {.ui_age_ms = 100, .data_mounted = true, .data_rw_ok = false, .imu_ok = true, .env_ok = true, .rtc_ok = true, .audio_ok = true}; hh_out_t o;
      ota_health_decide(&in, &o); CHECK(!o.confirm && !o.reboot, "data ro"); }
    CASE("回滚 · 温湿度传感器缺失只降级、仍确认");
    { hh_in_t in = {.ui_age_ms = 100, .data_mounted = true, .data_rw_ok = true, .imu_ok = true, .env_ok = false, .rtc_ok = true, .audio_ok = true}; hh_out_t o;
      ota_health_decide(&in, &o); CHECK(o.confirm && (o.degraded & HH_DEG_ENV), "env missing"); }

    CASE("正式公钥指纹（main/ota_pub_release.pem）与发布记录一致");
    { char fp[65]; char *want = slurp("release_fp.txt", NULL);
      CHECK(kota_key_fp(REAL_REL, REAL_RELn, fp) && !strcmp(fp, want), "fp=%s want=%s", fp, want);
      CHECK(!strncmp(fp, "5992bff3", 8) && !strcmp(fp + 60, "68da"), "指纹不是 5992bff3…68da：%s", fp); free(want); }

    printf("test_ota %d/%d\n", passes, fails);
    return fails ? 1 : 0;
}
