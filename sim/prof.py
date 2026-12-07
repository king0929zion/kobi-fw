#!/usr/bin/env python3
# 误差分布：python3 sim/prof.py light 42-storage → 按 20px 横条列出 MAE 与 (1-SSIM) 贡献，找出最该修的区域
import sys, numpy as np
sys.path.insert(0, __file__.rsplit('/', 1)[0])
from score import gauss
from PIL import Image
t, n = sys.argv[1], sys.argv[2]
A = np.asarray(Image.open(f'/workspace/work/kobi-os/shots/{t}/{n}.png').convert('RGB').resize((320, 240), Image.LANCZOS), float)
B = np.asarray(Image.open(f'/workspace/handoff/kobi/kobi-fw/sim/shots/{t}-{n}.png').convert('RGB'), float)
g = lambda X: X @ np.array([0.299, 0.587, 0.114])
a, b = g(A), g(B)
C1 = (0.01 * 255) ** 2; C2 = (0.03 * 255) ** 2
ma, mb = gauss(a), gauss(b); saa = gauss(a * a) - ma * ma; sbb = gauss(b * b) - mb * mb; sab = gauss(a * b) - ma * mb
S = ((2 * ma * mb + C1) * (2 * sab + C2)) / ((ma * ma + mb * mb + C1) * (saa + sbb + C2))
D = np.abs(A - B).mean(2)
print(f'total score {D.mean() + 100 * (1 - S.mean()):.2f}')
step = int(sys.argv[3]) if len(sys.argv) > 3 else 20
for y in range(0, 240, step):
    for x0, x1 in ((0, 107), (107, 214), (214, 320)):
        d = D[y:y + step, x0:x1].sum() / D.size; s = (1 - S[y:y + step, x0:x1]).sum() / S.size * 100
        print(f'y{y:3d} x{x0:3d}: mae {d:5.2f} ssim {s:5.2f}', end=' | ')
    print()
