#!/usr/bin/env python3
# r4.2 模拟器验收：驱动真实 LVGL 界面（build-sim/kobi_sim 脚本模式，触摸走 LVGL 输入设备），读调试行断言并出截图。
#   1 AI 工具改亮度（文字聊天 → 模型回放 set_brightness 工具调用 → 设置真实生效 → 模型第二轮回复）
#   2 资源分区缺失 / 损坏降级（字库全部换降级字体，界面仍可导航，开机提示）
#   3 桌面气泡（显示、轻点、横滑关闭、不在桌面不显示、气泡外的左拖仍进 AI）
#   4 温湿度页（正常 / 传感器缺失）
#   5 诊断页（内存、分区、资源、供应商测试入口）与系统更新页（默认占位源）
#   6 交互还原：通知中心顶边下拉跟手打开 / 上滑收起；桌面转场动画中被新手势接管
#   7 深色 Kobi：白身 #FFFFFF、眼 #17151C（主题 token 与截图像素）
# 用法：python3 tests/sim_r42.py [build-sim/kobi_sim] [截图目录]   退出码 = 失败项数
import os, re, subprocess, sys, tempfile, shutil
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SIM = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'build-sim', 'kobi_sim')
SHOTS = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, 'sim', 'shots-r42')
os.makedirs(SHOTS, exist_ok=True)
PASS = FAIL = 0; FAILS = []

def run(script, env=None, keep=None):
    d = tempfile.mkdtemp(prefix='kobi_r42_')
    try:
        open(os.path.join(d, 's.txt'), 'w').write(script)
        e = dict(os.environ, KOBI_SIM_DATA=os.path.join(d, 'data')); e.update(env or {})
        r = subprocess.run([SIM, os.path.join(d, 's.txt'), d], capture_output=True, text=True, env=e, timeout=300, cwd=ROOT)
        out = r.stdout + ('' if r.returncode == 0 else f'\nEXIT {r.returncode}\n' + r.stderr[-1500:])
        for f in os.listdir(d):
            if f.endswith('.ppm'): shutil.copy(os.path.join(d, f), os.path.join(SHOTS, f))
        return out
    finally:
        shutil.rmtree(d, ignore_errors=True)

def check(case, what, ok, detail=''):
    global PASS, FAIL
    if ok: PASS += 1
    else: FAIL += 1; FAILS.append(f'{case}：{what} {detail}')

def kv(prefix, out):
    return [dict(re.findall(r'(\w+)=(\S*)', m.group(0))) for m in re.finditer(r'^' + prefix + r' .*$', out, re.M)]

BOOT = 'shootmode 1\ntime 14:36\nboot\nwait 4000\nhome\nwait 500\n'

# ---------- 1 AI 工具改亮度 ----------
c = '1·AI 工具改亮度'
o = run(BOOT + 'prov https://api.deepseek.com/v1 deepseek-chat\ndevstate\ngo ai\nwait 900\naiask 把亮度调到 60\nwait 2500\ndevstate\naidump\nshot r42-ai-tool\nhome\nwait 300\ngo display\nwait 900\nshot r42-display-after-tool\ndevstate\n')
d = kv('DEV', o)
check(c, '开始亮度 100', d and d[0].get('bright') == '100', str(d[:1]))
check(c, '工具执行后亮度 = 60（设置真实生效）', len(d) > 1 and d[1].get('bright') == '60', str(d[1:2]))
check(c, '两轮模型请求（工具调用 + 结果回填后作答）', len(d) > 1 and d[1].get('llmRounds') == '2', str(d[1:2]))
check(c, 'AI 回复按工具结果作答（60）', 'AI|好的，亮度调到 60 了。' in o, o[o.find('AIDUMP'):o.find('AIDUMP-END')])
check(c, '显示设置页里亮度仍为 60', len(d) > 2 and d[2].get('bright') == '60' and d[2].get('top') == 'display', str(d[2:3]))

# ---------- 2 资源缺失 / 损坏降级 ----------
c = '2·资源分区缺失降级'
o = run(BOOT + 'resstate\nshot r42-res-missing-desk\ngo settings\nwait 900\nshot r42-res-missing-settings\ndevstate\n', env={'KOBI_RES': '/nonexistent/kobi-res.bin'})
r = kv('RES', o); d = kv('DEV', o)
check(c, '状态 missing（1），装载 0 个字库', r and r[0].get('status') == '1' and r[0].get('fonts') == '0', str(r))
check(c, '降级后仍能导航到设置页', d and d[0].get('top') == 'settings', str(d))
check(c, '没有崩溃', 'EXIT' not in o, o[-300:])
bad = os.path.join(tempfile.gettempdir(), 'kobi-res-bad.bin')
src = open(os.path.join(ROOT, 'build-sim', 'kobi-res.bin'), 'rb').read(); b = bytearray(src); b[len(b) // 2] ^= 0x55; open(bad, 'wb').write(b)
o = run(BOOT + 'resstate\nshot r42-res-bad-desk\ngo apps\nwait 900\ndevstate\n', env={'KOBI_RES': bad})
r = kv('RES', o); d = kv('DEV', o)
check(c, '损坏包：状态 bad_sha（3），全部降级', r and r[0].get('status') == '3' and r[0].get('fonts') == '0', str(r))
check(c, '损坏包：仍能进应用中心', d and d[0].get('top') == 'apps', str(d))
o = run(BOOT + 'resstate\n')
r = kv('RES', o)
check(c, '正常包：状态 ok，16 个字库', r and r[0].get('status') == '0' and r[0].get('fonts') == '16', str(r))

# ---------- 3 桌面气泡 ----------（频率上限按出厂 normal：两条间隔 ≥10 分钟，所以每条用独立一次运行）
c = '3·桌面气泡'
o = run(BOOT + 'wait 9000\nbubble 记得喝水哦，今天有点干\nwait 600\nshot r42-bubble\nbubstate\npress 240 60\nmove 256 60\nmove 280 61\nmove 310 62\nrelease\nwait 900\nbubstate\n')
bb = kv('BUB', o); st = kv('BUBST', o)
check(c, '桌面上发出并显示', bb and bb[0].get('posted') == '1' and bb[0].get('shown') == '1', str(bb[:1]))
check(c, '横滑 ≥60 px 后关闭', len(st) > 1 and st[0].get('shown') == '1' and st[1].get('shown') == '0', str(st))
o = run(BOOT + 'theme dark\nwait 300\nwait 9000\nbubble 深色模式下的气泡\nwait 600\nshot r42-bubble-dark\n')
bb = kv('BUB', o)
check(c, '深色模式显示', bb and bb[0].get('shown') == '1', str(bb))
o = run(BOOT + 'wait 9000\ngo apps\nwait 900\nbubble 不在桌面\n')
bb = kv('BUB', o)
check(c, '不在桌面时不显示', bb and bb[0].get('shown') == '0', str(bb))
o = run(BOOT + 'wait 9000\nbubble 气泡外左拖\nwait 400\npress 300 200\nmove 280 200\nmove 240 200\nmove 190 201\nmove 140 202\nrelease\nwait 1000\ndevstate\n')
d = kv('DEV', o)
check(c, '有气泡时在气泡外左拖仍进入 AI 页', d and d[0].get('top') == 'ai', str(d))

# ---------- 4 温湿度页 ----------
c = '4·温湿度页'
o = run(BOOT + 'go env\nwait 1500\nenvstate\nshot r42-env\ntheme dark\nwait 300\nshot r42-env-dark\n')
e = kv('ENV', o)
check(c, '有读数（补偿后）', e and e[0].get('ok') == '1', str(e))
o = run(BOOT + 'wait 100000\ngo env\nwait 1500\nenvstate\nshot r42-env-missing\n', env={'KOBI_SIM_NOENV': '1'})
e = kv('ENV', o)
check(c, '传感器缺失：状态 missing（3）、无读数', e and e[0].get('state') == '3' and e[0].get('ok') == '0', str(e))

# ---------- 5 诊断页 / 系统更新页 ----------
c = '5·诊断页'
SCROLL = 'press 160 200\nmove 160 185\nmove 160 170\nmove 160 155\nmove 160 140\nmove 160 125\nwait 200\nrelease\nwait 700\n'
o = run(BOOT + 'go diag\nwait 1200\nshot r42-diag-1\n' + SCROLL + 'shot r42-diag-2\n' + SCROLL + 'shot r42-diag-3\n' + SCROLL + 'shot r42-diag-4\n' + SCROLL + 'shot r42-diag-5\n' + SCROLL + 'shot r42-diag-6\ndevstate\n'
        'theme dark\nwait 300\nhome\nwait 100\ngo diag\nwait 1200\n' + SCROLL + SCROLL + 'shot r42-diag-dark\nhome\nwait 100\ntheme light\nwait 200\ngo update\nwait 1800\nshot r42-update\ndevstate\n')
d = kv('DEV', o)
check(c, '诊断页可打开且可滚动', d and d[0].get('top') == 'diag' and 'EXIT' not in o, str(d))
check(c, '系统更新页可打开', len(d) > 1 and d[1].get('top') == 'update', str(d))

# ---------- 6 交互还原 ----------
c = '6·通知中心跟手'
o = run(BOOT + 'press 160 4\nmove 160 20\nmove 160 60\nmark\nmove 160 110\nmove 160 150\nrelease\nwait 900\ndevstate\nshot r42-notif\n'
        'press 160 226\nmove 160 210\nmove 160 180\nmove 160 140\nmove 160 100\nrelease\nwait 900\ndevstate\n')
m = kv('MARK', o); d = kv('DEV', o)
check(c, '下拉过程中面板跟手（进度 0..1 之间）', m and 0.05 < float(m[0].get('sheet', -1)) < 0.6, str(m))
check(c, '松手后通知中心打开', d and d[0].get('top') == 'notif', str(d))
check(c, '上滑收起回到桌面', len(d) > 1 and d[1].get('top') == 'desktop', str(d))
SLOW = ''.join(f'move 160 {y}\nwait 30\n' for y in range(8, 44, 3))
o = run(BOOT + 'press 160 4\n' + SLOW + 'release\nwait 900\ndevstate\n')
d = kv('DEV', o)
check(c, '慢慢拉一点（<30%、低速）松手 → 弹回（不打开）', d and d[0].get('top') == 'desktop', str(d))
c = '6·转场动画中被接管'
o = run(BOOT + 'press 30 200\nmove 60 200\nmove 110 200\nmove 160 200\nrelease\nwait 60\nmark\npress 200 120\nmove 170 120\nmove 120 120\nmove 60 120\nmove 10 120\nwait 150\nrelease\nwait 1200\ndevstate\n')
m = kv('MARK', o); d = kv('DEV', o)
check(c, '甩向应用中心后动画进行中（未结束）', m and 0 < float(m[0].get('desk', -1)) < 1, str(m))
check(c, '按住往回拖 → 回到桌面（不是进入应用中心）', d and d[0].get('top') == 'desktop', str(d))
o = run(BOOT + 'press 30 200\nmove 60 200\nmove 110 200\nmove 160 200\nrelease\nwait 60\npress 200 120\nmove 220 120\nmove 250 120\nmove 300 120\nrelease\nwait 1200\ndevstate\n')
d = kv('DEV', o)
check(c, '接管后继续往前甩 → 进入应用中心', d and d[0].get('top') == 'apps', str(d))

# ---------- 7 深色 Kobi ----------
c = '7·深色 Kobi 白身'
o = run(BOOT + 'theme dark\nwait 400\nthemestate\nshot r42-desk-dark\ntheme light\nwait 400\nthemestate\n')
t = kv('THEME', o)
src = open(os.path.join(ROOT, 'components/kobi_ui/src/theme.c'), encoding='utf8').read()
check(c, '源码深色 token：t.kobi_body = H(FFFFFF); t.kobi_eye = H(17151C)', 't.kobi_body = H(FFFFFF); t.kobi_eye = H(17151C);' in src)
check(c, '源码浅色 token 不变：H(17203A) / H(F9F9F9)', 't.kobi_body = H(17203A); t.kobi_eye = H(F9F9F9);' in src)
hx = lambda h: tuple(int(h[i:i + 2], 16) for i in (0, 2, 4))
near = lambda a, b, tol=8: all(abs(x - y) <= tol for x, y in zip(a, b))   # 模拟器 lv_color 为 RGB565 存储，容差 8
check(c, '运行时深色：身体≈FFFFFF、眼≈17151C', t and t[0].get('dark') == '1' and near(hx(t[0]['body']), (255, 255, 255)) and near(hx(t[0]['eye']), (0x17, 0x15, 0x1C)), str(t))
try:
    from PIL import Image
    im = Image.open(os.path.join(SHOTS, 'r42-desk-dark.ppm')).convert('RGB')
    px = [im.getpixel((x, y)) for x in range(100, 220) for y in range(60, 180)]
    white = sum(1 for p in px if p == (255, 255, 255)); eye = sum(1 for p in px if abs(p[0] - 0x17) <= 8 and abs(p[1] - 0x15) <= 8 and abs(p[2] - 0x1C) <= 8)
    check(c, '截图：Kobi 区域大量纯白像素（身体）', white > 3000, f'white={white}')
    check(c, '截图：有眼睛颜色像素（#17151C，RGB565 容差 8）', eye > 30, f'eye={eye}')
except ImportError:
    check(c, '截图像素检查需要 PIL', False)

# 转 PNG
try:
    from PIL import Image
    for f in os.listdir(SHOTS):
        if f.endswith('.ppm'): Image.open(os.path.join(SHOTS, f)).save(os.path.join(SHOTS, f[:-4] + '.png')); os.remove(os.path.join(SHOTS, f))
except ImportError: pass
print(f'[r4.2 模拟器] AI 工具 / 资源降级 / 气泡 / 温湿度 / 诊断与更新 / 交互还原 / 深色 Kobi：{PASS} 项通过，{FAIL} 项失败')
for f in FAILS: print('  ✗', f)
sys.exit(min(FAIL, 100))
