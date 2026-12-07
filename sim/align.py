#!/usr/bin/env python3
# 局部对齐检查：python3 sim/align.py light 07-weather x0 y0 x1 y1 → 固件该区域整体平移多少像素最接近原型（只用于找布局偏差，不参与评分）
import sys, numpy as np
from PIL import Image
t, n = sys.argv[1], sys.argv[2]; x0, y0, x1, y1 = map(int, sys.argv[3:7])
A = np.asarray(Image.open(f'/workspace/work/kobi-os/shots/{t}/{n}.png').convert('L').resize((320, 240), Image.LANCZOS), float)
B = np.asarray(Image.open(f'/workspace/work/kobi-fw/sim/shots/{t}-{n}.png').convert('L'), float)
best = []
for dy in range(-4, 5):
    for dx in range(-4, 5):
        a = A[y0:y1, x0:x1]; b = B[y0 - dy:y1 - dy, x0 - dx:x1 - dx]
        best.append((np.abs(a - b).mean(), dx, dy))
best.sort()
print('移动(dx,dy) → MAE：', ', '.join(f'({dx},{dy}) {m:.2f}' for m, dx, dy in best[:4]), '| 不动', f'{[m for m,dx,dy in best if dx==0 and dy==0][0]:.2f}')
