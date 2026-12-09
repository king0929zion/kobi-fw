#!/usr/bin/env python3
# r4.1 模拟器验收（评审《Kobi 需要修复与改进》第 2 节「桌面手势」「画板与作品集」）
# 驱动真实 LVGL 界面（build-sim/kobi_sim 脚本模式，触摸走 LVGL 输入设备），读 DESK / GAL / DRAW 调试行断言。
# 用法：python3 tests/sim_r41.py [build-sim/kobi_sim]   退出码 = 失败项数（0 为全过）
import os, re, subprocess, sys, tempfile, shutil, json

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SIM = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'build-sim', 'kobi_sim')
PASS = FAIL = 0
FAILS = []

def run(name, script):
    d = tempfile.mkdtemp(prefix='kobi_r41_')
    try:
        sp = os.path.join(d, 's.txt'); open(sp, 'w').write(script)
        env = dict(os.environ, KOBI_SIM_DATA=os.path.join(d, 'data'))
        r = subprocess.run([SIM, sp, os.path.join(d, 'shots')], capture_output=True, text=True, env=env, timeout=110, cwd=ROOT)
        out = r.stdout
        if r.returncode != 0: out += f'\nEXIT {r.returncode}\n' + r.stderr[-2000:]
        return out
    finally:
        shutil.rmtree(d, ignore_errors=True)

def desk(out):
    L = []
    for m in re.finditer(r'^DESK (\{.*?\}) top=(\S+)', out, re.M):
        j = json.loads(m.group(1)); j['top'] = m.group(2); L.append(j)
    return L

def kv(line_re, out):
    L = []
    for m in re.finditer(line_re, out, re.M):
        L.append({k: (int(v) if re.fullmatch(r'-?\d+', v) else v) for k, v in re.findall(r'(\w+)=(\S+)', m.group(0))})
    return L

def check(case, what, ok, detail=''):
    global PASS, FAIL
    if ok: PASS += 1
    else: FAIL += 1; FAILS.append(f'{case}：{what} {detail}')

BOOT = 'boot\nwait 4000\nhome\nwait 1500\n'
# 拖 Kobi 向左超过 80 px 松手 = 正常进入 AI 页（用来确认取消后的桌面仍可继续操作）
FOLLOW = 'press 160 120\nwait 40\nmove 150 121\nmove 130 122\nmove 100 123\nmove 60 124\nrelease\nwait 1200\ndeskstate\n'

def rest_ok(case, s, after=''):
    """取消后桌面复原：未按下、无预显、无进行中的跟手转场、Kobi 偏移与形变归位、仍在桌面"""
    check(case, f'{after}仍在桌面', s['top'] == 'desktop', str(s))
    check(case, f'{after}按下状态已清', s['down'] is False, str(s))
    check(case, f'{after}预显已关', s['pv'] is False, str(s))
    check(case, f'{after}跟手转场已弹回', s['navActive'] is False, str(s))
    check(case, f'{after}Kobi 位置归位', abs(s['oxT']) < .01 and abs(s['oyT']) < .01, str(s))
    check(case, f'{after}Kobi 形状复原', abs(s['sx'] - 1) < .01 and abs(s['sy'] - 1) < .01 and abs(s['rot']) < .01, str(s))

def follow_ok(case, s):
    check(case, '之后正常左拖 Kobi 能进入 AI 页（桌面可继续操作）', s['top'] == 'ai', str(s))

# ---------- 2·桌面手势：三种取消 ----------
def g1():
    c = '2·手势 左拖后取消（拖 Kobi）'
    o = run(c, BOOT + 'press 160 120\nwait 60\nmove 150 122\nmove 135 125\nmove 115 128\ndeskstate\ntouchlost\nrelease\nwait 800\ndeskstate\n' + FOLLOW)
    D = desk(o)
    if len(D) != 3: check(c, '输出完整', False, o[-800:]); return
    check(c, '拖动中左侧 AI 预显出现', D[0]['pv'] is True and D[0]['oxT'] < -5, str(D[0]))
    check(c, '输入被接管计一次取消', D[1]['cancels'] == 1, str(D[1]))
    rest_ok(c, D[1]); follow_ok(c, D[2])
    c = '2·手势 左拖后取消（桌面空白处跟手转场）'
    o = run(c, BOOT + 'press 260 200\nwait 40\nmove 250 199\nmove 230 198\nmove 200 197\ndeskstate\ntouchlost\nrelease\nwait 800\ndeskstate\n' + FOLLOW)
    D = desk(o)
    if len(D) != 3: check(c, '输出完整', False, o[-800:]); return
    check(c, '拖动中已开始跟手转场', D[0]['navActive'] is True, str(D[0]))
    check(c, '取消计一次', D[1]['cancels'] == 1, str(D[1]))
    rest_ok(c, D[1]); follow_ok(c, D[2])

def g2():
    c = '2·手势 斜拖再折返（空白处）'
    o = run(c, BOOT + 'press 260 200\nwait 40\nmove 250 190\nmove 235 180\nmove 215 170\ndeskstate\nmove 240 185\nmove 262 202\nrelease\nwait 800\ndeskstate\n' + FOLLOW)
    D = desk(o)
    if len(D) != 3: check(c, '输出完整', False, o[-800:]); return
    check(c, '斜拖时按主方向开始转场', D[0]['navActive'] is True, str(D[0]))
    rest_ok(c, D[1], '折返松手后'); follow_ok(c, D[2])
    c = '2·手势 斜拖再折返（拖 Kobi）'
    o = run(c, BOOT + 'press 160 120\nwait 40\nmove 150 112\nmove 130 100\nmove 110 90\ndeskstate\nmove 140 108\nmove 161 121\nrelease\nwait 800\ndeskstate\n' + FOLLOW)
    D = desk(o)
    if len(D) != 3: check(c, '输出完整', False, o[-800:]); return
    check(c, '斜拖时 Kobi 跟手', abs(D[0]['oxT']) > 5, str(D[0]))
    rest_ok(c, D[1], '折返松手后'); follow_ok(c, D[2])

def g3():
    c = '2·手势 顶部通知抢占'
    # 拖 Kobi 向左到预显阶段 → 顶部横幅通知弹出并接管输入（PRESS_LOST/重置）→ 手指再松开
    o = run(c, BOOT + 'press 160 120\nwait 40\nmove 150 121\nmove 130 122\nmove 100 123\ndeskstate\noverlay banner\ntouchlost\nwait 30\nrelease\nwait 900\ndeskstate\nwait 5000\n' + FOLLOW)
    D = desk(o)
    if len(D) != 3: check(c, '输出完整', False, o[-800:]); return
    check(c, '抢占前已越过进入门槛（松手本会进入 AI）', D[0]['oxT'] <= -25 and D[0]['pv'] is True, str(D[0]))
    check(c, '抢占计一次取消，没有按松手提交导航', D[1]['cancels'] == 1 and D[1]['top'] == 'desktop', str(D[1]))
    rest_ok(c, D[1]); follow_ok(c, D[2])
    c = '2·手势 顶部通知抢占（空白处跟手转场进行到一半）'
    o = run(c, BOOT + 'press 300 200\nwait 40\nmove 290 200\nmove 240 200\nmove 180 200\nmove 140 200\ndeskstate\noverlay banner\ntouchlost\nwait 30\nrelease\nwait 900\ndeskstate\nwait 5000\n' + FOLLOW)
    D = desk(o)
    if len(D) != 3: check(c, '输出完整', False, o[-800:]); return
    check(c, '抢占前转场已过半', D[0]['navActive'] is True, str(D[0]))
    rest_ok(c, D[1]); follow_ok(c, D[2])

# ---------- 2·画板与作品集：25 幅画 ----------
def a1():
    c = '2·画板 25 幅画：第一幅与最新一幅都能打开'
    o = run(c, BOOT + 'artsgen 25\ngo draw\nwait 300\ngo drawGallery\nwait 800\ngalstate\ngalopen 0\ndrawstate\ngo drawGallery\nwait 800\ngalopen 24\ndrawstate\n')
    G = kv(r'^GAL .*$', o); W = kv(r'^DRAW .*$', o)
    if len(G) != 1 or len(W) != 2: check(c, '输出完整', False, o[-800:]); return
    g = G[0]
    check(c, '画廊列出全部 25 幅（不再在 24 幅处截断）', g['n'] == 25, str(g))
    check(c, '最新的排最前', g['first'] == 25 and g['last'] == 1, str(g))
    check(c, '缩略图分批画完（25 张）', g['thumbs'] == 25, str(g))
    check(c, '点最前一张打开第 25 幅（最新）', W[0]['art'] == 25 and W[0]['y0'] == 10 + 25 * 8 and W[0]['top'] == 'draw', str(W[0]))
    check(c, '点最后一张打开第 1 幅（最早）', W[1]['art'] == 1 and W[1]['y0'] == 10 + 1 * 8 and W[1]['top'] == 'draw', str(W[1]))
    c = '2·画板 超过上限 200 幅时显示最新的 200 幅'
    o = run(c, BOOT + 'artsgen 205\ngo draw\nwait 300\ngo drawGallery\nwait 3000\ngalstate\n')
    G = kv(r'^GAL .*$', o)
    if len(G) != 1: check(c, '输出完整', False, o[-800:]); return
    check(c, '最新 205 在最前、只列 200 幅、最早 5 幅不列', G[0]['n'] == 200 and G[0]['first'] == 205 and G[0]['last'] == 6, str(G[0]))

def a2():
    c = '2·画板 写盘失败保留草稿'
    o = run(c, BOOT + 'artsgen 25\ngo draw\nwait 300\ndrawnew\npress 60 100\nmove 80 110\nmove 120 130\nmove 160 140\nrelease\nwait 100\ndrawstate\n'
               'failwrite arts.json\ndrawsave\ndrawstate\nwait 2500\nfailwrite off\ndrawsave\ndrawstate\ngo drawGallery\nwait 800\ngalstate\n')
    W = kv(r'^DRAW .*$', o); G = kv(r'^GAL .*$', o)
    if len(W) != 3 or len(G) != 1: check(c, '输出完整', False, o[-800:]); return
    check(c, '画了一笔', W[0]['strokes'] == 1 and W[0]['art'] == -1, str(W[0]))
    f = W[1]
    check(c, '写盘失败：磁盘作品数不变（25）', f['disk_arts'] == 25, str(f))
    check(c, '写盘失败：不播放「已保存」Kobi 探头', f['peek'] == 0, str(f))
    check(c, '写盘失败：画布笔迹保留', f['strokes'] == 1 and f['y0'] == 100, str(f))
    check(c, '写盘失败：草稿文件保留笔迹', f['draft_strokes'] == 1, str(f))
    check(c, '写盘失败：不占用作品编号', f['art'] == -1, str(f))
    s = W[2]
    check(c, '恢复后再存：成功写入第 26 幅并播放探头', s['disk_arts'] == 26 and s['art'] == 26 and s['peek'] == 1, str(s))
    check(c, '画廊里新作品排最前', G[0]['n'] == 26 and G[0]['first'] == 26, str(G[0]))

if __name__ == '__main__':
    if not os.access(SIM, os.X_OK):
        print(f'未找到模拟器 {SIM}（先运行 python3 sim/build_sim.py）'); sys.exit(2)
    for f in (g1, g2, g3, a1, a2): f()
    for x in FAILS: print('  ✗', x)
    print(f'[r4.1 模拟器] 手势取消 3 类 6 场景 + 画板 3 场景：{PASS} 项通过，{FAIL} 项失败')
    sys.exit(min(FAIL, 125))
