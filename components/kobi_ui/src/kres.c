/* Kobi OS r4.2 资源分区字库装载（与平台无关：设备给 mmap 地址，模拟器 / 主机测试给读进内存的文件）。
 * 字库对象在这里定义为可写的 lv_font_t（其它文件按 kui.h 以 const 引用，链接到同一个符号）；
 * 大数组（位图、字形描述、unicode 列表、kern）留在资源包里就地引用，只有 dsc / cmap 结构在堆上（PSRAM）。
 * 注意：本文件不能 include kui.h（那里把这些字库声明为 const）。 */
#include "lvgl.h"
#include "kres.h"
#ifdef ESP_PLATFORM
#include "mbedtls/sha256.h"   /* 硬件 SHA：5 MB 约 0.1 s */
static void sha256(const void *d, size_t n, uint8_t out[32]) { mbedtls_sha256(d, n, out, 0); }
#else
#include "kapi.h"            /* 主机 / 模拟器：kc_sha256（纯 C） */
static void sha256(const void *d, size_t n, uint8_t out[32]) { kc_sha256(d, n, out); }
#endif
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* 由 tools/res_fonts.txt 生成的字库列表（顺序无关，按名字匹配） */
lv_font_t kobi_font_b10, kobi_font_b11, kobi_font_b12, kobi_font_b13, kobi_font_b14, kobi_font_b15, kobi_font_b16, kobi_font_b20, kobi_font_r11, kobi_font_r12, kobi_font_r13, kobi_font_r15, kobi_font_r15x, kobi_font_r16, kobi_font_r16x, kobi_font_r20;
extern const lv_font_t kobi_font_fb12;     /* 内置降级字体（tools/gen_res.py --fallback-c 生成） */
typedef struct { const char *name; lv_font_t *f; } slot_t;
static const slot_t SLOTS[] = {
    {"kobi_font_b10", &kobi_font_b10},
    {"kobi_font_b11", &kobi_font_b11},
    {"kobi_font_b12", &kobi_font_b12},
    {"kobi_font_b13", &kobi_font_b13},
    {"kobi_font_b14", &kobi_font_b14},
    {"kobi_font_b15", &kobi_font_b15},
    {"kobi_font_b16", &kobi_font_b16},
    {"kobi_font_b20", &kobi_font_b20},
    {"kobi_font_r11", &kobi_font_r11},
    {"kobi_font_r12", &kobi_font_r12},
    {"kobi_font_r13", &kobi_font_r13},
    {"kobi_font_r15", &kobi_font_r15},
    {"kobi_font_r15x", &kobi_font_r15x},
    {"kobi_font_r16", &kobi_font_r16},
    {"kobi_font_r16x", &kobi_font_r16x},
    {"kobi_font_r20", &kobi_font_r20},
};
#define NSLOT ((int)(sizeof SLOTS / sizeof SLOTS[0]))

typedef struct __attribute__((packed)) {
    char magic[4]; uint16_t fmt, nfont; uint32_t total, ver; char tag[16]; uint8_t sha[32];
} hdr_t;
typedef struct __attribute__((packed)) {
    char name[24]; int32_t line_height, base_line; int8_t ul_pos, ul_thick; uint8_t subpx, bpp, bitmap_format, kern_classes;
    uint16_t kern_scale, cmap_num, stride; int16_t fallback; uint16_t pad;
    uint32_t off_bitmap, len_bitmap, off_gdsc, n_glyph, off_cmaps, off_kids, off_kvals, kern_cnt; uint8_t has_kern; uint8_t pad2[15];
} ent_t;
typedef struct __attribute__((packed)) {
    uint32_t range_start; uint16_t range_length, glyph_id_start, list_length; uint8_t type, pad; uint32_t off_uni, off_ofs;
} cmap_t;
_Static_assert(sizeof(hdr_t) == 64, "hdr"); _Static_assert(sizeof(ent_t) == 96, "ent"); _Static_assert(sizeof(cmap_t) == 20, "cmap");
_Static_assert(sizeof(lv_font_fmt_txt_glyph_dsc_t) == 16, "资源包按 LV_FONT_FMT_TXT_LARGE 布局（16 B 字形描述）");

static kres_status_t s_st = KRES_MISSING;
static uint32_t s_ver; static char s_tag[17]; static uint8_t s_sha[32]; static size_t s_len; static int s_n;
typedef struct { lv_font_fmt_txt_dsc_t dsc; lv_font_fmt_txt_kern_pair_t kern; lv_font_fmt_txt_cmap_t cmaps[]; } built_t;
static built_t *s_built[NSLOT];

static void fallback_all(void)
{
    for (int i = 0; i < NSLOT; i++) { free(s_built[i]); s_built[i] = NULL; *SLOTS[i].f = kobi_font_fb12; }
}
static bool in(size_t off, size_t n, size_t len) { return off <= len && n <= len - off; }
kres_status_t kres_load(const uint8_t *b, size_t len)
{
    s_n = 0; s_len = 0;
    const hdr_t *h = (const hdr_t *)b;
    if (!b || len < sizeof(hdr_t) || memcmp(h->magic, "KRES", 4)) { s_st = b && len >= 4 && b[0] == 0xFF ? KRES_MISSING : (b ? KRES_BAD_HEADER : KRES_MISSING); fallback_all(); return s_st; }
    if (h->fmt != KRES_FMT || h->total > len || h->total < sizeof(hdr_t) + (size_t)h->nfont * sizeof(ent_t) || h->ver < KRES_MIN_VER) { s_st = KRES_BAD_HEADER; fallback_all(); return s_st; }
    s_ver = h->ver; memcpy(s_tag, h->tag, 16); s_tag[16] = 0; memcpy(s_sha, h->sha, 32);
    uint8_t d[32]; sha256(b + 64, h->total - 64, d);
    if (memcmp(d, h->sha, 32)) { s_st = KRES_BAD_SHA; fallback_all(); return s_st; }
    s_len = h->total;
    const ent_t *E = (const ent_t *)(b + 64);
    int found = 0;
    for (int i = 0; i < NSLOT; i++) {
        free(s_built[i]); s_built[i] = NULL;
        const ent_t *e = NULL; int ei = -1;
        for (int k = 0; k < h->nfont; k++) if (!strncmp(E[k].name, SLOTS[i].name, 24)) { e = &E[k]; ei = k; break; }
        (void)ei;
        if (!e || !in(e->off_bitmap, e->len_bitmap, s_len) || !in(e->off_gdsc, (size_t)e->n_glyph * 16, s_len) || !in(e->off_cmaps, (size_t)e->cmap_num * sizeof(cmap_t), s_len)
            || e->kern_classes || (e->has_kern && (!in(e->off_kids, (size_t)e->kern_cnt * 4, s_len) || !in(e->off_kvals, e->kern_cnt, s_len)))) { *SLOTS[i].f = kobi_font_fb12; continue; }
        built_t *bt = (built_t *)calloc(1, sizeof(built_t) + e->cmap_num * sizeof(lv_font_fmt_txt_cmap_t));   /* 大于阈值的 malloc 走 PSRAM */
        if (!bt) { s_st = KRES_NOMEM; fallback_all(); return s_st; }
        const cmap_t *C = (const cmap_t *)(b + e->off_cmaps);
        bool ok = true;
        for (int c = 0; c < e->cmap_num; c++) {
            lv_font_fmt_txt_cmap_t *o = &bt->cmaps[c];
            o->range_start = C[c].range_start; o->range_length = C[c].range_length; o->glyph_id_start = C[c].glyph_id_start;
            o->list_length = C[c].list_length; o->type = (lv_font_fmt_txt_cmap_type_t)C[c].type;
            if (C[c].off_uni && !in(C[c].off_uni, (size_t)C[c].list_length * 2, s_len)) ok = false;
            if (C[c].off_ofs && !in(C[c].off_ofs, C[c].type == LV_FONT_FMT_TXT_CMAP_FORMAT0_FULL ? C[c].range_length : C[c].list_length, s_len)) ok = false;
            o->unicode_list = C[c].off_uni ? (const uint16_t *)(b + C[c].off_uni) : NULL;
            o->glyph_id_ofs_list = C[c].off_ofs ? (const void *)(b + C[c].off_ofs) : NULL;
        }
        if (!ok) { free(bt); *SLOTS[i].f = kobi_font_fb12; continue; }
        bt->dsc.glyph_bitmap = b + e->off_bitmap;
        bt->dsc.glyph_dsc = (const lv_font_fmt_txt_glyph_dsc_t *)(b + e->off_gdsc);
        bt->dsc.cmaps = bt->cmaps; bt->dsc.cmap_num = e->cmap_num; bt->dsc.bpp = e->bpp; bt->dsc.bitmap_format = e->bitmap_format;
        bt->dsc.kern_scale = e->kern_scale; bt->dsc.kern_classes = 0; bt->dsc.stride = (uint8_t)e->stride;
        if (e->has_kern) { bt->kern.glyph_ids = b + e->off_kids; bt->kern.values = (const int8_t *)(b + e->off_kvals); bt->kern.pair_cnt = e->kern_cnt; bt->kern.glyph_ids_size = 1; bt->dsc.kern_dsc = &bt->kern; }
        lv_font_t *f = SLOTS[i].f; memset(f, 0, sizeof *f);
        f->get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt; f->get_glyph_bitmap = lv_font_get_bitmap_fmt_txt;
        f->line_height = e->line_height; f->base_line = e->base_line; f->subpx = e->subpx;
        f->underline_position = e->ul_pos; f->underline_thickness = e->ul_thick;
        f->dsc = &bt->dsc;
        if (e->fallback >= 0 && e->fallback < h->nfont) {
            for (int k = 0; k < NSLOT; k++) if (!strncmp(E[e->fallback].name, SLOTS[k].name, 24)) f->fallback = SLOTS[k].f;
        }
        s_built[i] = bt; found++;
    }
    s_n = found;
    s_st = found == NSLOT ? KRES_OK : KRES_INCOMPLETE;
    return s_st;
}
kres_status_t kres_status(void) { return s_st; }
const char *kres_status_name(kres_status_t s)
{
    static const char *const N[] = {"ok", "missing", "bad_header", "bad_sha", "incomplete", "nomem"};
    return (unsigned)s < 6 ? N[s] : "unknown";
}
uint32_t kres_version(void) { return s_ver; }
const char *kres_tag(void) { return s_tag; }
size_t kres_size(void) { return s_len; }
int kres_font_count(void) { return s_n; }
void kres_sha_hex(char out[65]) { for (int i = 0; i < 32; i++) sprintf(out + i * 2, "%02x", s_sha[i]); out[64] = 0; }
