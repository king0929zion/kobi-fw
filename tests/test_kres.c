/* r4.2 资源分区（KRES）主机测试：真实 kres.c + LVGL 9.5（与模拟器同一份）+ gen_res.py 生成的真资源包。
 * 用例：完整包装载与字形查询、缺失（NULL / 擦除态 0xFF）、头损坏、截断、版本/格式不符、数据被改（SHA 不符）、
 *       缺一个字库（不完整，单个字库降级）、越界偏移（不崩溃、单个降级）、失败后重新装载恢复、降级字体覆盖提示文案。
 * 用法：test_kres <kobi-res.bin> */
#include "lvgl.h"
#include "kres.h"
#include "kapi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int passes, fails; static const char *g_case = "";
#define CHECK(c, ...) do { if (c) passes++; else { fails++; printf("  ✗ [%s] ", g_case); printf(__VA_ARGS__); printf("  (%s:%d)\n", __FILE__, __LINE__); } } while (0)
#define CASE(n) do { g_case = n; printf("· %s\n", n); } while (0)

extern lv_font_t kobi_font_b10, kobi_font_b11, kobi_font_b12, kobi_font_b13, kobi_font_b14, kobi_font_b15, kobi_font_b16, kobi_font_b20,
                 kobi_font_r11, kobi_font_r12, kobi_font_r13, kobi_font_r15, kobi_font_r15x, kobi_font_r16, kobi_font_r16x, kobi_font_r20;
extern const lv_font_t kobi_font_fb12;
static lv_font_t *const ALL[] = {&kobi_font_b10, &kobi_font_b11, &kobi_font_b12, &kobi_font_b13, &kobi_font_b14, &kobi_font_b15, &kobi_font_b16, &kobi_font_b20,
                                 &kobi_font_r11, &kobi_font_r12, &kobi_font_r13, &kobi_font_r15, &kobi_font_r15x, &kobi_font_r16, &kobi_font_r16x, &kobi_font_r20};
#define NALL 16
static bool is_fb(const lv_font_t *f) { return f->dsc == kobi_font_fb12.dsc && f->line_height == kobi_font_fb12.line_height; }
static int n_fb(void) { int n = 0; for (int i = 0; i < NALL; i++) n += is_fb(ALL[i]); return n; }
static bool glyph(const lv_font_t *f, uint32_t cp) { lv_font_glyph_dsc_t g; memset(&g, 0, sizeof g); return lv_font_get_glyph_dsc(f, &g, cp, 0) && g.box_w > 0; }
static void reseal(uint8_t *b) { uint32_t total; memcpy(&total, b + 8, 4); kc_sha256(b + 64, total - 64, b + 32); }   /* 改完数据重算 SHA（模拟「签名正确但内容异常」的包） */

int main(int argc, char **argv)
{
    if (argc < 2) { printf("用法：test_kres kobi-res.bin\n"); return 2; }
    FILE *f = fopen(argv[1], "rb"); if (!f) { printf("打不开 %s\n", argv[1]); return 2; }
    fseek(f, 0, SEEK_END); size_t len = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *pkg = malloc(len), *w = malloc(len); if (fread(pkg, 1, len, f) != len) return 2; fclose(f);
    lv_init();
    kres_status_t s;

    CASE("完整资源包：16 个字库全部就地装载");
    s = kres_load(pkg, len);
    CHECK(s == KRES_OK && kres_font_count() == 16 && n_fb() == 0, "s=%s n=%d fb=%d", kres_status_name(s), kres_font_count(), n_fb());
    CHECK(kres_version() >= KRES_MIN_VER && !strcmp(kres_tag(), "r4.2") && kres_size() == len, "ver=%u tag=%s size=%zu", (unsigned)kres_version(), kres_tag(), kres_size());
    CHECK(glyph(&kobi_font_r12, 0x4E2D /* 中 */) && glyph(&kobi_font_b14, 0x6E29 /* 温 */) && glyph(&kobi_font_r16, 'A'), "常用字形缺失");
    { char h[65]; kres_sha_hex(h); CHECK(strlen(h) == 64, "sha hex"); }
    CHECK(kobi_font_r12.dsc && ((const lv_font_fmt_txt_dsc_t *)kobi_font_r12.dsc)->glyph_bitmap >= pkg && ((const lv_font_fmt_txt_dsc_t *)kobi_font_r12.dsc)->glyph_bitmap < pkg + len,
          "位图不是就地引用（被复制了）");

    CASE("缺失：没有映射（NULL）→ 全部降级字体");
    s = kres_load(NULL, 0); CHECK(s == KRES_MISSING && n_fb() == NALL, "s=%s fb=%d", kres_status_name(s), n_fb());
    CASE("缺失：res 分区是擦除态（全 0xFF）");
    memset(w, 0xFF, 65536); s = kres_load(w, 65536); CHECK(s == KRES_MISSING && n_fb() == NALL, "s=%s", kres_status_name(s));
    CASE("降级字体覆盖 ASCII 与提示文案（「字库资源缺失或损坏」）");
    CHECK(glyph(&kobi_font_r12, 'K') && glyph(&kobi_font_b14, 0x5B57 /* 字 */) && glyph(&kobi_font_r16, 0x635F /* 损 */), "降级字体缺提示文案字形");
    CHECK(!glyph(&kobi_font_r12, 0x9F99 /* 龙：不在提示文案里 */), "降级字体竟有无关汉字（应是精简子集）");

    CASE("恢复：降级后再给完整包 → 重新 OK");
    s = kres_load(pkg, len); CHECK(s == KRES_OK && n_fb() == 0, "s=%s", kres_status_name(s));

    CASE("头损坏：magic 不对");
    memcpy(w, pkg, len); w[0] = 'X'; s = kres_load(w, len); CHECK(s == KRES_BAD_HEADER && n_fb() == NALL, "s=%s", kres_status_name(s));
    CASE("截断：分区里只有前一半（刷写中断）");
    s = kres_load(pkg, len / 2); CHECK(s == KRES_BAD_HEADER && n_fb() == NALL, "s=%s", kres_status_name(s));
    CASE("截断：只有 10 字节");
    s = kres_load(pkg, 10); CHECK(s == KRES_BAD_HEADER || s == KRES_MISSING, "s=%s", kres_status_name(s));
    CASE("格式号不符（fmt=2）");
    memcpy(w, pkg, len); w[4] = 2; w[5] = 0; s = kres_load(w, len); CHECK(s == KRES_BAD_HEADER, "s=%s", kres_status_name(s));
    CASE("资源版本低于固件要求（ver=0）");
    memcpy(w, pkg, len); memset(w + 12, 0, 4); s = kres_load(w, len); CHECK(s == KRES_BAD_HEADER, "s=%s", kres_status_name(s));
    CASE("数据被改 1 字节 → SHA 不符 → 全部降级");
    memcpy(w, pkg, len); w[len - 100] ^= 0x5A; s = kres_load(w, len); CHECK(s == KRES_BAD_SHA && n_fb() == NALL, "s=%s", kres_status_name(s));

    uint16_t nfont; memcpy(&nfont, pkg + 6, 2);
    CASE("缺一个字库（kobi_font_b20 改名，SHA 重算）→ 不完整，仅该字库降级");
    memcpy(w, pkg, len);
    { int hit = -1; for (int k = 0; k < nfont; k++) if (!strncmp((char *)w + 64 + k * 96, "kobi_font_b20", 24)) hit = k;
      CHECK(hit >= 0, "包里没有 b20");
      if (hit >= 0) { memcpy(w + 64 + hit * 96, "kobi_font_zz", 13); reseal(w); s = kres_load(w, len);
        CHECK(s == KRES_INCOMPLETE && kres_font_count() == 15 && is_fb(&kobi_font_b20) && !is_fb(&kobi_font_r12), "s=%s n=%d", kres_status_name(s), kres_font_count()); } }
    CASE("越界偏移（off_bitmap 指向包外，SHA 重算）→ 不崩溃，仅该字库降级");
    memcpy(w, pkg, len);
    { uint32_t big = (uint32_t)len + 4096; memcpy(w + 64 + 0 * 96 + 48, &big, 4); reseal(w); s = kres_load(w, len);
      char nm[25] = {0}; memcpy(nm, w + 64, 24);
      CHECK(s == KRES_INCOMPLETE && kres_font_count() == 15, "s=%s n=%d (%s)", kres_status_name(s), kres_font_count(), nm); }
    CASE("越界 cmap 数量（cmap_num 巨大，SHA 重算）→ 不崩溃");
    memcpy(w, pkg, len);
    { uint16_t cn = 0xFFFF; memcpy(w + 64 + 1 * 96 + 40, &cn, 2); reseal(w); s = kres_load(w, len);
      CHECK(s == KRES_INCOMPLETE || s == KRES_OK, "s=%s", kres_status_name(s)); }
    CASE("最后再装完整包 → OK（状态不残留）");
    s = kres_load(pkg, len); CHECK(s == KRES_OK && kres_font_count() == 16 && n_fb() == 0, "s=%s", kres_status_name(s));

    printf("test_kres %d/%d\n", passes, fails);
    free(pkg); free(w);
    return fails ? 1 : 0;
}
