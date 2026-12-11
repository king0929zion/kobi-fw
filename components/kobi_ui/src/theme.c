/* M3 色彩 token（与原型 src/style.css 完全一致） */
#include "kui.h"

kui_theme_t T;
/* RGB565 屏：按“最近值”量化（LVGL 默认截断 >>3，会让近白的浅紫底色偏粉），这里先四舍五入到 565 再交给 LVGL */
static uint32_t q565(uint32_t c)
{
    uint32_t r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    uint32_t r5 = (r * 31 + 127) / 255, g6 = (g * 63 + 127) / 255, b5 = (b * 31 + 127) / 255;
    return (r5 << 19) | (g6 << 10) | (b5 << 3);
}
#define H(x) lv_color_hex(q565(0x##x))

void kui_theme_apply(bool dark)
{
    kui_theme_t t;
    t.dark = dark;
    if (!dark) {
        t.bg = H(F8F6FC); t.sc_lowest = H(FFFFFF); t.sc_low = H(F2EFF8); t.sc = H(ECE9F3); t.sc_high = H(E6E3EE); t.sc_highest = H(E0DDE8);
        t.on_surface = H(1C1B20); t.on_surface_var = H(4A4553); t.outline = H(7A7582); t.outline_var = H(CAC4D0);
        t.primary = H(6C5BA7); t.on_primary = H(FFFFFF); t.primary_c = H(E9DDFF); t.on_primary_c = H(2A1A63);
        t.secondary = H(4F6390); t.on_secondary = H(FFFFFF); t.secondary_c = H(DAE2FF); t.on_secondary_c = H(0E1D42);
        t.tertiary = H(3A6A5A); t.on_tertiary = H(FFFFFF); t.tertiary_c = H(C8EEDC); t.on_tertiary_c = H(05261B);
        t.apricot = H(8A5A2E); t.apricot_c = H(FFE0C8); t.on_apricot_c = H(3A1E06);
        t.rose = H(8E4A60); t.rose_c = H(FFD9E3); t.on_rose_c = H(3B0A1E);
        t.error = H(BA1A1A); t.on_error = H(FFFFFF); t.error_c = H(FFDAD6); t.on_error_c = H(410002);
        t.notif_bg = H(EEE7FB);
        t.kobi_body = H(17203A); t.kobi_eye = H(F9F9F9);        /* 2026-12-06 用户决定：浅色墨色球 + 白眼，无投影 */
        t.desk_bg = H(FDFBFF); t.dd_a = H(F2EDFF); t.dd_b = H(FFEEE3); t.dd_c = H(E5F3EB);   /* 桌面方案 B */
    } else {
        t.bg = H(141218); t.sc_lowest = H(0F0D13); t.sc_low = H(1D1B20); t.sc = H(211F26); t.sc_high = H(2B2930); t.sc_highest = H(36343B);
        t.on_surface = H(E6E0E9); t.on_surface_var = H(CAC4D0); t.outline = H(938F99); t.outline_var = H(49454F);
        t.primary = H(CFBCFF); t.on_primary = H(381E72); t.primary_c = H(4F378B); t.on_primary_c = H(EADDFF);
        t.secondary = H(B4C5F8); t.on_secondary = H(1C2E57); t.secondary_c = H(33446E); t.on_secondary_c = H(DAE2FF);
        t.tertiary = H(A9D2C0); t.on_tertiary = H(11372A); t.tertiary_c = H(2A5444); t.on_tertiary_c = H(C5EEDB);
        t.apricot = H(F2BC8F); t.apricot_c = H(5E3B1A); t.on_apricot_c = H(FFDCC0);
        t.rose = H(F0B3C6); t.rose_c = H(5D2A3A); t.on_rose_c = H(FFD9E2);
        t.error = H(FFB4AB); t.on_error = H(690005); t.error_c = H(93000A); t.on_error_c = H(FFDAD6);
        t.notif_bg = H(221D2E);
        t.kobi_body = H(FFFFFF); t.kobi_eye = H(17151C);        /* 2026-12-11 皇上定稿：深色白身（身体 FFFFFF + 眼 17151C；与原型 style.css 深色 token 相同，原型注释仍写「暂定」，以本定稿为准） */
        t.desk_bg = H(1C1A23); t.dd_a = H(28233A); t.dd_b = H(2C2430); t.dd_c = H(1F2A27);
    }
    T = t;
}
