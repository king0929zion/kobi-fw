#!/usr/bin/env python3
# r4.3 模拟器验收：驱动真实 LVGL 界面（build-sim/kobi_sim 脚本模式），读调试行断言并出截图（sim/shots-r43）。
#   1 默认（全关）与 r4.2 一致：闲置只按自动息屏，不暗屏
#   2 暗屏：1 分钟无人触碰 → 背光 20%，第一下触摸只唤醒（不进 AI / 不触发按钮）
#   3 夜间模式：23:30 闲置 60 秒 → Kobi 闭眼、背光极暗；触摸唤醒 → 犯困表情、全亮；30 秒后回到极暗
#   4 情绪：闲置 6 分钟 → 无聊（blase）+ 情绪气泡；摸 Kobi → 开心；关闭情绪 → 默认表情
#   5 设置页：人设与称呼、息屏与夜间（截图 + 改设置后接口读回）
#   6 协议 1.3 读接口在模拟器里可用（/power、/kobi/mood、/persona/preview、/chats、/coredump）
# 用法：python3 tests/sim_r43.py [build-sim/kobi_sim] [截图目录]   退出码 = 失败项数
import os, re, subprocess, sys, tempfile, shutil, json
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SIM = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'build-sim', 'kobi_sim')
SHOTS = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, 'sim', 'shots-r43')
os.makedirs(SHOTS, exist_ok=True)
PASS = FAIL = 0; FAILS = []

def run(script, env=None):
    d = tempfile.mkdtemp(prefix='kobi_r43_')
    try:
        open(os.path.join(d, 's.txt'), 'w').write(script)
        e = dict(os.environ, KOBI_SIM_DATA=os.path.join(d, 'data')); e.update(env or {})
        r = subprocess.run([SIM, os.path.join(d, 's.txt'), d], capture_output=True, text=True, env=e, timeout=600, cwd=ROOT)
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

def st(out):
    return [dict(re.findall(r'(\w+)=(\S*)', m.group(0))) for m in re.finditer(r'^R43 .*$', out, re.M)]

def kapis(out):
    res = []
    for m in re.finditer(r'^KAPI (\d+) (.*)$', out, re.M):
        try: res.append((int(m.group(1)), json.loads(m.group(2))))
        except Exception: res.append((int(m.group(1)), None))
    return res

BOOT = 'shootmode 1\ntime 14:36\nboot\nwait 4000\nhome\nwait 500\n'

# ---------- 1 默认全关 ----------
c = '1·默认与 r4.2 一致'
o = run(BOOT + 'r43state\nskip 61000\nr43state\nskip 60000\nr43state\n')
s = st(o)
check(c, '开机 active、背光 100', s and s[0].get('power') == 'active' and s[0].get('bl') == '100', str(s[:1]))
check(c, '闲置 61 秒不暗屏', len(s) > 1 and s[1].get('power') == 'active' and s[1].get('bl') == '100', str(s[1:2]))
check(c, '闲置 121 秒按 r4.2 熄屏', len(s) > 2 and s[2].get('power') == 'off', str(s[2:3]))
check(c, '没有崩溃', 'EXIT' not in o, o[-300:])

# ---------- 2 暗屏 ----------
c = '2·暗屏'
o = run(BOOT + 'r43set {"power":{"dimAfterMin":1},"display":{"screenOffSec":300}}\nskip 61000\nr43state\nshot r43-dim-desk\n'
        'press 40 120\nrelease 40 120\nwait 400\nr43state\nskip 2000\nr43state\n')
s = st(o)
check(c, '1 分钟后 dim、背光 20%', s and s[0].get('power') == 'dim' and s[0].get('bl') == '20', str(s[:1]))
check(c, '第一下触摸只唤醒：回到 active、全亮，仍在桌面', len(s) > 1 and s[1].get('power') == 'active' and s[1].get('bl') == '100' and s[1].get('top') == 'desktop', str(s[1:2]))
check(c, '唤醒后 2 秒保持 active', len(s) > 2 and s[2].get('power') == 'active', str(s[2:3]))

# ---------- 3 夜间模式 ----------
c = '3·夜间模式'
o = run('shootmode 1\ntime 23:30\nboot\nwait 4000\nhome\nwait 500\n'
        'r43set {"power":{"nightMode":true,"nightLevel":3,"nightWakeSec":30}}\nr43state\nskip 61000\nr43state\nshot r43-night-desk\n'
        'press 160 120\nrelease 160 120\nwait 500\nr43state\nshot r43-night-wake\nskip 31000\nr43state\n'
        'kapiget /api/v1/power\n')
s = st(o)
check(c, '时段内仍在用：active', s and s[0].get('power') == 'active', str(s[:1]))
check(c, '闲置 60 秒 → night、背光 3%、睡着（ferme）', len(s) > 1 and s[1].get('power') == 'night' and s[1].get('bl') == '3' and s[1].get('mood') == 'sleeping', str(s[1:2]))
check(c, '触摸唤醒 → night_wake、全亮', len(s) > 2 and s[2].get('power') == 'night_wake' and s[2].get('bl') == '100', str(s[2:3]))
check(c, '30 秒后回到 night', len(s) > 3 and s[3].get('power') == 'night' and s[3].get('bl') == '3', str(s[3:4]))
k = kapis(o)
check(c, 'GET /power 报 night 且 nightWindow', k and k[-1][0] == 200 and k[-1][1].get('state') == 'night' and k[-1][1].get('nightWindow') is True, str(k[-1:]))

# ---------- 4 情绪（自动息屏设为「从不」：熄屏 / 暗屏期间情绪暂停，不会在黑屏里变无聊） ----------
c = '4·情绪状态机'
o = run(BOOT + 'r43set {"display":{"screenOffSec":0}}\nr43state\nskip 361000\nr43state\nbubstate\nshot r43-mood-bored\n'
        'press 160 120\nrelease 160 120\nwait 300\nr43state\nbubstate\nshot r43-mood-happy\n'
        'r43set {"kobi":{"mood":false}}\nwait 1200\nr43state\n')
s = st(o)
check(c, '开机平静', s and s[0].get('mood') == 'calm', str(s[:1]))
check(c, '闲置 6 分钟 → 无聊（blase）', len(s) > 1 and s[1].get('mood') == 'bored' and s[1].get('expr') == 'blase', str(s[1:2]))
check(c, '无聊冒情绪气泡', re.search(r'^BUBST shown=1 text=.*无聊', o, re.M) is not None, o[o.find('BUBST'):o.find('BUBST') + 120])
check(c, '摸 Kobi → 开心', len(s) > 2 and s[2].get('mood') == 'happy', str(s[2:3]))
bs = re.findall(r'^BUBST shown=(\d)', o, re.M)
check(c, '不再无聊 → 「好无聊」气泡收起', len(bs) > 1 and bs[1] == '0', str(bs))
check(c, '关闭情绪 → calm（默认表情）', len(s) > 3 and s[3].get('mood') == 'calm', str(s[3:4]))

# ---------- 4b App 刚连上 → 好奇 ----------
c = '4b·App 刚连上'
o = run(BOOT + 'r43set {"display":{"screenOffSec":0}}\nr43state\nappconn\nwait 300\nr43state\nshot r43-mood-curious\nskip 61000\nr43state\n'
        'r43set {"kobi":{"mood":false}}\nappconn\nwait 300\nr43state\n')
s = st(o)
check(c, 'App 连上 → 好奇（curieux）', len(s) > 1 and s[1].get('mood') == 'curious' and s[1].get('expr') == 'curieux', str(s[1:2]))
check(c, '1 分钟后回到平静', len(s) > 2 and s[2].get('mood') == 'calm', str(s[2:3]))
check(c, '情绪关闭时不变', len(s) > 3 and s[3].get('mood') == 'calm', str(s[3:4]))

# ---------- 5 设置页 ----------
c = '5·设置页'
o = run(BOOT + 'r43set {"kobi":{"callUser":"皇上","speechStyle":"classical"}}\ngo personaCall\nwait 900\nshot r43-persona-call\ndevstate\n'
        'go power\nwait 900\nshot r43-power\nr43set {"power":{"nightMode":true}}\ngo display\nwait 300\ngo power\nwait 900\nshot r43-power-night\ndevstate\n'
        'go display\nwait 900\nshot r43-display\ngo personal\nwait 900\nshot r43-personal\n'
        'kapiget /api/v1/persona/preview\n')
d = [dict(re.findall(r'(\w+)=(\S*)', m.group(0))) for m in re.finditer(r'^DEV .*$', o, re.M)]
check(c, '人设与称呼页可打开', d and d[0].get('top') == 'personaCall', str(d[:1]))
check(c, '息屏与夜间页可打开', len(d) > 1 and d[1].get('top') == 'power', str(d[1:2]))
k = kapis(o)
check(c, '人设预览含称呼与古风', k and k[-1][1] and '皇上' in k[-1][1].get('text', '') and '宫廷' in k[-1][1].get('text', ''), str(k[-1:])[:200])
check(c, '没有崩溃', 'EXIT' not in o, o[-300:])

# ---------- 6 协议读接口 ----------
c = '6·协议 1.3 读接口'
o = run(BOOT + 'kapiget /api/v1/kobi/mood\nkapiget /api/v1/chats\nkapiget /api/v1/coredump\nkapiget /api/v1/hello\n')
k = kapis(o)
check(c, '/kobi/mood 200', len(k) > 0 and k[0][0] == 200 and k[0][1].get('enabled') is True, str(k[:1]))
check(c, '/chats 200（空列表）', len(k) > 1 and k[1][0] == 200 and isinstance(k[1][1].get('items'), list), str(k[1:2]))
check(c, '/coredump 无转储 state=none', len(k) > 2 and k[2][0] == 200 and k[2][1].get('state') == 'none', str(k[2:3]))
check(c, 'hello protoMinor 3 / fw r4.3.4', len(k) > 3 and k[3][1].get('protoMinor') == 3 and k[3][1].get('fw') == 'r4.3.4', str(k[3:4]))

# PPM → PNG（便于查看）
try:
    from PIL import Image
    for f in os.listdir(SHOTS):
        if f.endswith('.ppm'):
            Image.open(os.path.join(SHOTS, f)).save(os.path.join(SHOTS, f[:-4] + '.png')); os.remove(os.path.join(SHOTS, f))
except Exception as ex:
    print('PNG 转换跳过：', ex)

print(f'r4.3 模拟器：通过 {PASS} 项，失败 {FAIL} 项')
for f in FAILS: print('  ✗ ' + f)
sys.exit(FAIL)
