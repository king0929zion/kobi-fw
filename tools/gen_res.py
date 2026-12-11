#!/usr/bin/env python3
"""Kobi OS r4.2 资源分区打包：把 tools/res_fonts.txt 列出的 LVGL 字库（lv_font_conv 生成的 C 文件）解析成
与指针无关的二进制资源包 kobi-res.bin，烧到 res 分区；固件 kres.c 开机 mmap 后就地使用（不占 RAM）。

格式 KRES v1（小端）：
  头 64 B   : "KRES" u16 fmt=1 u16 nfont u32 total_len u32 res_ver char tag[16] u8 sha256[32]（对 [64, total_len) 求）
  字库表     : nfont × 96 B（见 ENTRY）
  cmap 表    : 每条 20 B：u32 range_start u16 range_length u16 glyph_id_start u16 list_length u8 type u8 0 u32 off_unicode u32 off_ofs
  数据区     : glyph_bitmap / glyph_dsc（16 B：u32 bitmap_index u32 adv_w u16 box_w u16 box_h i16 ofs_x i16 ofs_y，即 LV_FONT_FMT_TXT_LARGE 布局）
              / unicode_list(u16) / glyph_id_ofs_list(u8) / kern glyph_ids(u16) / kern values(i8)，各自 4 字节对齐
所有 off_* 相对资源包开头；0 = NULL。

另可输出缺资源时的内置降级字库（--fallback-c）：从 kobi_font_r12 抽 ASCII + 提示文案用到的字。

用法：gen_res.py <fonts 目录> <输出 kobi-res.bin> [--ver N] [--tag r4.2] [--fallback-c out.c]
"""
import re, sys, struct, hashlib, os, argparse

FMT = 1
ENTRY = struct.Struct('<24s ii bbBBBB H H H h H IIIIIIII B 15x')   # 96 B
assert ENTRY.size == 96, ENTRY.size
CMAP = struct.Struct('<IHHHBBII')
assert CMAP.size == 20
TYPES = {'LV_FONT_FMT_TXT_CMAP_FORMAT0_FULL': 0, 'LV_FONT_FMT_TXT_CMAP_SPARSE_FULL': 1,
         'LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY': 2, 'LV_FONT_FMT_TXT_CMAP_SPARSE_TINY': 3}
FALLBACK_TEXT = '字库资源缺失或损坏请用电脑重新刷写资源分区设置诊断启动与关于设备版本重启恢复出厂确认取消返回正在检查更新'

def arr(src, name):
    m = re.search(r'\b' + re.escape(name) + r'\[\]\s*=\s*\{(.*?)\};', src, re.S)
    if not m: return None
    body = re.sub(r'/\*.*?\*/', '', m.group(1), flags=re.S)
    return [int(x, 0) for x in re.findall(r'-?0x[0-9a-fA-F]+|-?\d+', body)]

def field(src, name, default=None):
    m = re.search(r'\.' + name + r'\s*=\s*([^,\n}]+)', src)
    return m.group(1).strip() if m else default

def parse(path):
    s = open(path, encoding='utf8').read()
    name = os.path.basename(path)[:-2]
    f = {'name': name}
    f['bitmap'] = bytes(arr(s, 'glyph_bitmap'))
    gm = re.search(r'glyph_dsc\[\]\s*=\s*\{(.*?)\n\};', s, re.S)
    g = []
    for e in re.finditer(r'\{\.bitmap_index = (\d+), \.adv_w = (\d+), \.box_w = (\d+), \.box_h = (\d+), \.ofs_x = (-?\d+), \.ofs_y = (-?\d+)\}', gm.group(1)):
        g.append(tuple(int(x) for x in e.groups()))
    f['glyphs'] = g
    cm = re.search(r'cmaps\[\]\s*=\s*\{(.*?)\n\};', s, re.S).group(1)
    cmaps = []
    for e in re.finditer(r'\{\s*\.range_start = (\d+), \.range_length = (\d+), \.glyph_id_start = (\d+),\s*\.unicode_list = (\w+), \.glyph_id_ofs_list = (\w+), \.list_length = (\d+), \.type = (\w+)\s*\}', cm, re.S):
        rs, rl, gs, ul, ol, ll, ty = e.groups()
        cmaps.append({'rs': int(rs), 'rl': int(rl), 'gs': int(gs), 'll': int(ll), 'type': TYPES[ty],
                      'uni': None if ul == 'NULL' else arr(s, ul), 'ofs': None if ol == 'NULL' else arr(s, ol)})
    f['cmaps'] = cmaps
    dm = re.search(r'font_dsc\s*=\s*\{(.*?)\n\};', s, re.S).group(1)
    f['kern_scale'] = int(field(dm, 'kern_scale', '0')); f['bpp'] = int(field(dm, 'bpp')); f['bitmap_format'] = int(field(dm, 'bitmap_format', '0'))
    f['kern_classes'] = int(field(dm, 'kern_classes', '0')); f['stride'] = int(field(dm, 'stride', '0'))
    assert f['kern_classes'] == 0, name + '：不支持 kern classes'
    assert int(field(dm, 'cmap_num')) == len(cmaps), name + '：cmap 数不符'
    kd = field(dm, 'kern_dsc', 'NULL')
    if kd != 'NULL':
        f['kids'] = arr(s, 'kern_pair_glyph_ids'); f['kvals'] = arr(s, 'kern_pair_values')
        km = re.search(r'kern_pairs\s*=\s*\{(.*?)\};', s, re.S).group(1)
        f['kcnt'] = int(field(km, 'pair_cnt')); f['kidsz'] = int(field(km, 'glyph_ids_size'))
        assert f['kidsz'] == 1, name + '：kern glyph_ids 只支持 uint16'
        assert len(f['kids']) == 2 * f['kcnt'] and len(f['kvals']) == f['kcnt']
    else:
        f['kids'] = f['kvals'] = None; f['kcnt'] = 0; f['kidsz'] = 0
    fm = re.search(r'lv_font_t ' + name + r'\s*=\s*\{(.*?)\n\};', s, re.S).group(1)
    f['line_height'] = int(field(fm, 'line_height')); f['base_line'] = int(field(fm, 'base_line'))
    f['ul_pos'] = int(field(fm, 'underline_position', '0')); f['ul_thick'] = int(field(fm, 'underline_thickness', '0'))
    sp = field(fm, 'subpx', 'LV_FONT_SUBPX_NONE'); f['subpx'] = {'LV_FONT_SUBPX_NONE': 0, 'LV_FONT_SUBPX_HOR': 1, 'LV_FONT_SUBPX_VER': 2, 'LV_FONT_SUBPX_BOTH': 3}[sp]
    fb = field(fm, 'fallback', 'NULL'); f['fallback'] = None if fb == 'NULL' else fb.lstrip('&')
    return f

def pack(fonts, ver, tag):
    n = len(fonts)
    idx = {f['name']: i for i, f in enumerate(fonts)}
    ncmap = sum(len(f['cmaps']) for f in fonts)
    data = bytearray()
    base = 64 + n * ENTRY.size + ncmap * CMAP.size
    def put(b):
        while (base + len(data)) % 4: data.append(0)
        off = base + len(data); data.extend(b); return off
    entries = []; cmap_recs = []
    cmap_off = 64 + n * ENTRY.size
    for f in fonts:
        ob = put(f['bitmap'])
        og = put(b''.join(struct.pack('<IIHHhh', *g) for g in f['glyphs']))
        oc = cmap_off + len(cmap_recs) * CMAP.size
        for c in f['cmaps']:
            ou = put(struct.pack('<%dH' % len(c['uni']), *c['uni'])) if c['uni'] is not None else 0
            oo = put(bytes(c['ofs'])) if c['ofs'] is not None else 0
            cmap_recs.append(CMAP.pack(c['rs'], c['rl'], c['gs'], c['ll'], c['type'], 0, ou, oo))
        oki = put(struct.pack('<%dH' % len(f['kids']), *f['kids'])) if f['kids'] else 0
        okv = put(struct.pack('<%db' % len(f['kvals']), *f['kvals'])) if f['kvals'] else 0
        fbi = idx.get(f['fallback'], -1) if f['fallback'] else -1
        if f['fallback'] and fbi < 0: raise SystemExit(f['name'] + ' 的 fallback ' + f['fallback'] + ' 不在资源包里')
        entries.append(ENTRY.pack(f['name'].encode(), f['line_height'], f['base_line'], f['ul_pos'], f['ul_thick'], f['subpx'], f['bpp'],
                                  f['bitmap_format'], 0, f['kern_scale'], len(f['cmaps']), f['stride'], fbi, 0,
                                  ob, len(f['bitmap']), og, len(f['glyphs']), oc, oki, okv, f['kcnt'], 1 if f['kids'] else 0))
    body = b''.join(entries) + b''.join(cmap_recs) + bytes(data)
    total = 64 + len(body)
    sha = hashlib.sha256(body).digest()
    hdr = struct.pack('<4sHHII16s32s', b'KRES', FMT, n, total, ver, tag.encode()[:16], sha)
    assert len(hdr) == 64
    return hdr + body

def fallback_c(r12, out, extra):
    """从 kobi_font_r12 抽 ASCII + 提示文案的字，生成内置降级字库 kobi_font_fb12（缺资源分区时代替所有中文字库）"""
    cps = sorted(set(range(0x20, 0x7F)) | {ord(c) for c in extra})
    def gid(cp):
        for c in r12['cmaps']:
            rcp = cp - c['rs']
            if rcp < 0 or rcp >= c['rl']: continue
            if c['uni'] is None:
                return c['gs'] + (rcp if c['ofs'] is None else c['ofs'][rcp])
            if rcp in c['uni']:
                k = c['uni'].index(rcp); return c['gs'] + (k if c['ofs'] is None else c['ofs'][k])
        return None
    g = r12['glyphs']; bm = r12['bitmap']
    def slice_of(i):
        start = g[i][0]
        nxt = [x[0] for x in g[i + 1:] if x[0] > start]
        end = nxt[0] if nxt else len(bm)
        return bm[start:end] if g[i][2] and g[i][3] else b''
    keep = [(cp, gid(cp)) for cp in cps]; keep = [(cp, i) for cp, i in keep if i]
    newbm = bytearray(); newg = [(0, 0, 0, 0, 0, 0)]; uni = []
    for cp, i in keep:
        b = slice_of(i); bi = len(newbm); newbm += b
        x = g[i]; newg.append((bi, x[1], x[2], x[3], x[4], x[5])); uni.append(cp - 0x20)
    L = []
    L.append('/* 自动生成（tools/gen_res.py --fallback-c）：资源分区缺失 / 损坏时代替全部中文字库的内置降级字体。')
    L.append(' * 从 kobi_font_r12（Noto Sans SC / DejaVu Sans，SIL OFL / Bitstream Vera 许可）抽取 ASCII 与提示文案用到的 %d 个字。 */' % len(keep))
    L.append('#include "lvgl.h"')
    L.append('static const uint8_t fb_bitmap[] = {' + ','.join(str(b) for b in newbm) + '};')
    L.append('static const lv_font_fmt_txt_glyph_dsc_t fb_glyph[] = {' + ','.join('{.bitmap_index=%d,.adv_w=%d,.box_w=%d,.box_h=%d,.ofs_x=%d,.ofs_y=%d}' % t for t in newg) + '};')
    L.append('static const uint16_t fb_uni[] = {' + ','.join(str(u) for u in uni) + '};')
    L.append('static const lv_font_fmt_txt_cmap_t fb_cmap[] = {{.range_start=0x20,.range_length=%d,.glyph_id_start=1,.unicode_list=fb_uni,.glyph_id_ofs_list=NULL,.list_length=%d,.type=LV_FONT_FMT_TXT_CMAP_SPARSE_TINY}};' % (uni[-1] + 1, len(uni)))
    L.append('static const lv_font_fmt_txt_dsc_t fb_dsc = {.glyph_bitmap=fb_bitmap,.glyph_dsc=fb_glyph,.cmaps=fb_cmap,.kern_dsc=NULL,.kern_scale=0,.cmap_num=1,.bpp=%d,.kern_classes=0,.bitmap_format=%d};' % (r12['bpp'], r12['bitmap_format']))
    L.append('const lv_font_t kobi_font_fb12 = {.get_glyph_dsc=lv_font_get_glyph_dsc_fmt_txt,.get_glyph_bitmap=lv_font_get_bitmap_fmt_txt,.line_height=%d,.base_line=%d,.subpx=LV_FONT_SUBPX_NONE,.underline_position=%d,.underline_thickness=%d,.dsc=&fb_dsc};' % (r12['line_height'], r12['base_line'], r12['ul_pos'], r12['ul_thick']))
    open(out, 'w', encoding='utf8').write('\n'.join(L) + '\n')

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('fonts_dir'); ap.add_argument('out')
    ap.add_argument('--ver', type=int, default=1); ap.add_argument('--tag', default='r4.2')
    ap.add_argument('--list', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), 'res_fonts.txt'))
    ap.add_argument('--fallback-c')
    a = ap.parse_args()
    names = [l.strip() for l in open(a.list, encoding='utf8') if l.strip() and not l.startswith('#')]
    fonts = [parse(os.path.join(a.fonts_dir, n + '.c')) for n in names]
    blob = pack(fonts, a.ver, a.tag)
    tmp = a.out + '.tmp'; open(tmp, 'wb').write(blob); os.replace(tmp, a.out)
    print('kobi-res.bin: %d 个字库，%d 字节，sha256 %s' % (len(fonts), len(blob), hashlib.sha256(blob).hexdigest()))
    if a.fallback_c:
        r12 = next(f for f in fonts if f['name'] == 'kobi_font_r12')
        fallback_c(r12, a.fallback_c, FALLBACK_TEXT + '，。、：（）「」·…—')

if __name__ == '__main__':
    main()
