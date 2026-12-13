#!/usr/bin/env python3
# 角色装饰贴纸：从 3×3 素材图裁出 9 个透明背景贴纸（去外部白底，保留黑描边与内部白色），
# 外加一圈实色浅描边（无模糊、无阴影、无光晕），输出：
#   components/kobi_ui/assets/deco_gen.c  LVGL RGB565A8 图像 + 参数表（锚点、偏移、宽度、旋转，单位：Kobi 引擎单位，身体半径 = 100）
#   tools/deco_png/*.png                  透明 PNG（原型 HTML 与对照用）
import sys, os, json
import numpy as np
from PIL import Image
from collections import deque
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = sys.argv[1] if len(sys.argv) > 1 else '/workspace/files/uploads/1000250294-4f6aa5f83f8c.png'
OUTC = os.path.join(ROOT, 'components/kobi_ui/assets/deco_gen.c')
OUTP = os.path.join(ROOT, 'tools/deco_png'); os.makedirs(OUTP, exist_ok=True)
PX_PER_UNIT = 0.62          # 贴纸分辨率：每个引擎单位多少像素（桌面 Kobi 约 0.43 px/单位 × 最大缩放 1.4）
RING = 10                   # 浅描边宽度（素材像素，约等于成品 2.5 px）
RING_RGB = (244, 241, 248)

# id, 中文名, 宽度(单位), 贴纸锚点(0..1), 锚点放在相对身体中心的位置(单位, y 向下), 旋转(度)
# r3.1 左右镜像：参考图角色眼睛朝左，Kobi 眼睛朝右，所以全部装饰以身体竖直中线镜像——
#   贴纸图像水平翻转（MIRROR），锚点 x → 1−x，水平偏移取反，旋转角取反。下表已是镜像后的值（r3 原值见注释）。
MIRROR = True
DECOS = [   # 身体直径 = 200 单位；帽檐压在 y≈-80，高于眼睛上沿（眼睛上沿实测 -65～-80）
    ('firehat', '消防帽', 204, (0.50, 0.80), (0, -80), 5),       # r3: (0.50,0.80) (0,-80) -5
    ('chili',   '辣椒',   140, (0.58, 0.78), (-6, -95), 8),      # r3: (0.42,0.78) (6,-95) -8   蒂朝左
    ('propeller','竹蜻蜓', 150, (0.55, 0.96), (0, -97), 0),      # r3: (0.45,0.96) (0,-97) 0
    ('cowboy',  '牛仔帽', 220, (0.50, 0.74), (0, -84), 6),       # r3: (0.50,0.74) (0,-84) -6
    ('duck',    '小黄鸭', 100, (0.48, 0.93), (-4, -94), 0),      # r3: (0.52,0.93) (4,-94) 0    鸭头朝右
    ('splash',  '水花',   110, (0.58, 0.88), (-30, -90), -10),   # r3: (0.42,0.88) (30,-90) 10  头顶偏左
    ('pencil',  '铅笔',   118, (0.50, 0.50), (-102, -62), 0),    # r3: (0.50,0.50) (102,-62) 0  左上斜插
    ('cat',     '小白猫', 110, (0.50, 0.86), (-30, -94), -8),    # r3: (0.50,0.86) (30,-94) 8   头顶偏左
    ('scarf',   '围巾',   220, (0.58, 0.42), (-6, 58), -4),      # r3: (0.42,0.42) (6,58) 4     尾巴左下
]

def extract(cell):
    a = np.asarray(cell.convert('RGB')).astype(np.int32)
    h, w, _ = a.shape
    mn = a.min(axis=2)
    bg_like = mn > 225                     # 近白
    outside = np.zeros((h, w), bool)
    q = deque()
    for x in range(w):
        for y in (0, h - 1):
            if bg_like[y, x] and not outside[y, x]: outside[y, x] = True; q.append((y, x))
    for y in range(h):
        for x in (0, w - 1):
            if bg_like[y, x] and not outside[y, x]: outside[y, x] = True; q.append((y, x))
    while q:
        y, x = q.popleft()
        for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            ny, nx = y + dy, x + dx
            if 0 <= ny < h and 0 <= nx < w and not outside[ny, nx] and bg_like[ny, nx]:
                outside[ny, nx] = True; q.append((ny, nx))
    alpha = np.where(outside, 0, 255).astype(np.float64)
    rgb = a.astype(np.float64)
    # 边缘抗锯齿：贴着外部白底的浅灰像素 → 半透明黑
    near = np.zeros_like(outside)
    for dy in (-2, -1, 0, 1, 2):
        for dx in (-2, -1, 0, 1, 2):
            near |= np.roll(np.roll(outside, dy, 0), dx, 1)
    edge = near & ~outside & (mn > 60)
    k = np.clip((255 - mn) / 195.0, 0, 1)
    alpha[edge] = 255 * k[edge]
    rgb[edge] = 20
    ys, xs = np.where(alpha > 8)
    y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
    pad = RING + 4
    A = np.zeros((y1 - y0 + 2 * pad, x1 - x0 + 2 * pad)); C = np.zeros(A.shape + (3,))
    A[pad:-pad, pad:-pad] = alpha[y0:y1, x0:x1]; C[pad:-pad, pad:-pad] = rgb[y0:y1, x0:x1]
    # 实色浅描边：二值膨胀（圆盘），不做模糊
    solid = A > 128
    ring = np.zeros_like(solid)
    rr = RING
    for dy in range(-rr, rr + 1):
        for dx in range(-rr, rr + 1):
            if dx * dx + dy * dy <= rr * rr: ring |= np.roll(np.roll(solid, dy, 0), dx, 1)
    out_a = np.maximum(A, ring * 255.0)
    af = A / 255.0
    out_c = C * af[..., None] + np.array(RING_RGB) * (1 - af[..., None]) * ring[..., None]
    img = np.dstack([np.clip(out_c, 0, 255), out_a]).astype(np.uint8)
    return Image.fromarray(img, 'RGBA')

def shrink(st, tw):
    """预乘缩放，避免描边处出现白边"""
    th = max(8, round(st.height * tw / st.width))
    arr = np.asarray(st).astype(np.float64); al = arr[..., 3:4] / 255
    pm = Image.fromarray(np.dstack([arr[..., :3] * al, arr[..., 3:]]).astype(np.uint8), 'RGBA').resize((tw, th), Image.LANCZOS)
    p = np.asarray(pm).astype(np.float64); a2 = p[..., 3:4] / 255
    rgb = np.where(a2 > 0, p[..., :3] / np.maximum(a2, 1e-6), 0)
    return Image.fromarray(np.dstack([np.clip(rgb, 0, 255), p[..., 3:]]).astype(np.uint8), 'RGBA')

def to_rgb565a8(im):
    a = np.asarray(im).astype(np.uint16)
    r, g, b, al = a[..., 0], a[..., 1], a[..., 2], a[..., 3]
    c = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return c.astype('<u2').tobytes() + al.astype(np.uint8).tobytes()

_s = Image.open(SRC).convert('RGBA'); src = Image.new('RGB', _s.size, 'white'); src.paste(_s, mask=_s.split()[3]); W, H = src.size   # 素材自带透明底：先铺白再统一处理
cw, ch = W // 3, H // 3
lines = ['/* 自动生成：tools/gen_deco.py（角色装饰贴纸，RGB565A8，无阴影无光晕） */', '#include "kobi_deco.h"', '']
meta = []; proto = []
for i, (did, name, wu, anc, pos, rot) in enumerate(DECOS):
    cell = src.crop(((i % 3) * cw, (i // 3) * ch, (i % 3 + 1) * cw, (i // 3 + 1) * ch))
    st = extract(cell)
    if MIRROR: st = st.transpose(Image.FLIP_LEFT_RIGHT)
    st.save(os.path.join(OUTP, f'{did}.png'))
    tw = max(8, round(wu * PX_PER_UNIT))
    small = shrink(st, tw); th = small.height
    small.save(os.path.join(OUTP, f'{did}_small.png'))
    data = to_rgb565a8(small)
    lines.append(f'static const uint8_t deco_{did}_map[{len(data)}] = {{')
    for o in range(0, len(data), 24): lines.append('  ' + ','.join(f'0x{b:02x}' for b in data[o:o + 24]) + ',')
    lines.append('};')
    meta.append((did, name, tw, th, wu, anc, pos, rot))
    proto.append((did, name, wu, anc, pos, rot, st))
    print(f'{did:10s} {name} {tw}x{th}')
lines.append('#include "deco_seasonal_maps.inc"')
lines.append('const kobi_deco_t KOBI_DECOS[KOBI_DECO_N] = {')
for did, name, tw, th, wu, anc, pos, rot in meta:
    F = lambda v: f'{float(v):.3f}f'
    lines.append(f'  {{"{did}", "{name}", deco_{did}_map, {tw}, {th}, {F(wu)}, {F(anc[0])}, {F(anc[1])}, {F(pos[0])}, {F(pos[1])}, {F(rot)}}},')
lines.append('#include "deco_seasonal_entries.inc"')
lines.append('};')
open(OUTC, 'w').write('\n'.join(lines) + '\n')
json.dump([{'id': d, 'name': n, 'w_units': wu, 'anchor': a, 'pos': p, 'rot': r} for d, n, tw, th, wu, a, p, r in meta],
          open(os.path.join(OUTP, 'deco.json'), 'w'), ensure_ascii=False, indent=1)

# 原型同步：kobi-os/src/deco.js 用同一份参数表与同一批（已镜像）贴纸，宽 = max(96, 0.9×单位) 像素
import base64, io
PROTO = '/workspace/work/kobi-os/src/deco.js'
if os.path.exists(PROTO):
    lines_js = open(PROTO, encoding='utf-8').read().split('\n')
    arr = []
    for did, name, wu, anc, pos, rot, st in proto:
        im = shrink(st, max(96, round(wu * 0.9))); bio = io.BytesIO(); im.save(bio, 'PNG', optimize=True)
        arr.append({'id': did, 'name': name, 'w_units': wu, 'anchor': list(anc), 'pos': list(pos), 'rot': rot,
                    'ar': round(im.height / im.width, 4), 'src': 'data:image/png;base64,' + base64.b64encode(bio.getvalue()).decode()})
    i = next(k for k, l in enumerate(lines_js) if l.startswith('const DECOS='))
    lines_js[i] = 'const DECOS=' + json.dumps(arr, ensure_ascii=False) + ';'
    open(PROTO, 'w', encoding='utf-8').write('\n'.join(lines_js)); print('原型 deco.js 已同步')
