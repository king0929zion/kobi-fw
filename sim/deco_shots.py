#!/usr/bin/env python3
# 角色装饰效果图：9 个装饰 × 桌面（浅色 / 深色）+ 装饰选择页 + AI / 时钟 / 番茄钟同步，拼成 deco-r3.png
import subprocess, os
from PIL import Image, ImageDraw, ImageFont
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'build-sim/deco'); os.makedirs(OUT, exist_ok=True)
NAMES = ['消防帽', '辣椒', '竹蜻蜓', '牛仔帽', '小黄鸭', '水花', '铅笔', '小白猫', '围巾']
lines = ['wait 300']
for th in ('light', 'dark'):
    lines.append(f'theme {th}')
    for i in range(1, 10): lines += ['home', f'deco {i}', 'wait 900', f'shot {th}-desk-{i}']
lines += ['theme light', 'deco 8', 'home', 'go deco', 'wait 900', 'shot light-page', 'theme dark', 'home', 'go deco', 'wait 900', 'shot dark-page', 'theme light',
          'deco 1', 'home', 'go ai', 'wait 900', 'shot light-ai', 'deco 9', 'home', 'go clock', 'wait 900', 'shot light-clock', 'deco 3', 'home', 'go pomo', 'wait 900', 'shot light-pomo', 'deco 0']
sc = os.path.join(OUT, 'script.txt'); open(sc, 'w').write('\n'.join(lines) + '\n')
r = subprocess.run([os.path.join(ROOT, 'build-sim/kobi_sim'), sc, OUT], cwd=ROOT, capture_output=True, text=True, timeout=110)
F = [f for f in ('/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc', '/workspace/work/kobi-sdk/fonts/NotoSansSC-Regular.otf') if os.path.exists(f)][0]
font = ImageFont.truetype(F, 16); big = ImageFont.truetype(F, 20)
W, H, G = 320, 240, 12
img = Image.new('RGB', (9 * (W + G) + G, 3 * (H + 30) + 3 * (H + 30) // 3 + 70), '#E9E6EF')
d = ImageDraw.Draw(img)
d.text((G, 12), 'Kobi OS r3.1 · 角色装饰（左右镜像，固件模拟器截图）· 第一行浅色桌面，第二行深色桌面，第三行：选择页（浅 / 深）与 AI、时钟、番茄钟同步', fill='#333', font=big)
for row, th in enumerate(('light', 'dark')):
    for i in range(9):
        x, y = G + i * (W + G), 50 + row * (H + 30)
        img.paste(Image.open(os.path.join(OUT, f'{th}-desk-{i + 1}.ppm')), (x, y + 22)); d.text((x, y), f'{i + 1} {NAMES[i]}', fill='#333', font=font)
extra = [('light-page', '选择页（浅色）'), ('dark-page', '选择页（深色）'), ('light-ai', 'AI 页 · 消防帽'), ('light-clock', '时钟 · 围巾'), ('light-pomo', '番茄钟 · 竹蜻蜓')]
for i, (n, t) in enumerate(extra):
    x, y = G + i * (W + G), 50 + 2 * (H + 30)
    img.paste(Image.open(os.path.join(OUT, n + '.ppm')), (x, y + 22)); d.text((x, y), t, fill='#333', font=font)
img = img.crop((0, 0, img.width, 50 + 3 * (H + 30) + 10))
img.save(os.path.join(ROOT, 'deco-r3.png')); print('deco-r3.png', img.size, r.stdout[-200:])
