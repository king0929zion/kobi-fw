#!/usr/bin/env python3
# 逐页细看：python3 sim/diff.py light 07-weather [06-clock …] → /tmp/diff.png
# 每行：原型（缩到 320×240 后 2× 放大）| 固件 | 差异热图（RGB 绝对差，越亮差越大）
import sys, os, numpy as np
from PIL import Image
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
t = sys.argv[1]; names = sys.argv[2:]
S = 2; W, H = 320 * S, 240 * S
img = Image.new('RGB', (W * 3 + 20, len(names) * (H + 10)), '#888')
for i, n in enumerate(names):
    A = Image.open(f'/workspace/work/kobi-os/shots/{t}/{n}.png').convert('RGB').resize((320, 240), Image.LANCZOS)
    B = Image.open(f'{ROOT}/sim/shots/{t}-{n}.png').convert('RGB')
    d = np.abs(np.asarray(A, float) - np.asarray(B, float)).mean(2)
    hm = Image.fromarray(np.clip(d * 3, 0, 255).astype(np.uint8)).convert('RGB')
    for j, im in enumerate((A, B, hm)): img.paste(im.resize((W, H), Image.NEAREST), (j * (W + 10), i * (H + 10)))
img.save(sys.argv[0].endswith('diff.py') and '/tmp/diff.png')
