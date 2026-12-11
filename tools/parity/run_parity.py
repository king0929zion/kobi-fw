#!/usr/bin/env python3
"""r4.2 交互还原 · 轨迹对比：同一组触摸样本分别喂给原型真实代码（node，tools/parity/proto_trace.js）和固件真实 LVGL 界面（模拟器 build-sim/kobi_sim），
比较「跟手阶段」与「松手后弹簧阶段」的进度轨迹，换算成屏幕像素误差。输出 build-host/parity/parity.json 与 Markdown 表（stdout）。
用法：python3 tools/parity/run_parity.py [原型 src 目录]   退出码 1 = 有场景超过阈值（跟手 ≤1 px、动画 ≤3 px，含 ±1 帧对齐后）"""
import json, os, re, subprocess, sys, tempfile, shutil
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = sys.argv[1] if len(sys.argv) > 1 else '/workspace/handoff/kobi/原型/kobi-os/src'
SIM = os.path.join(ROOT, 'build-sim', 'kobi_sim')
OUT = os.path.join(ROOT, 'build-host', 'parity'); os.makedirs(OUT, exist_ok=True)
BOOT = 'boot\nwait 4000\nhome\nwait 1500\nshootmode 1\n'
DIST = {'apps': 320, 'ai': 150, 'control': 240, 'nc': 240}

def line(t0, x0, y0, x1, y1, ms, step=30):
    n = max(1, round(ms / step)); return [[t0 + i * step, round(x0 + (x1 - x0) * i / n), round(y0 + (y1 - y0) * i / n)] for i in range(n + 1)]

# 场景：样本 [t(ms), x, y]（原型坐标以 Kobi 中心起拖；固件从空白处起拖 —— 固件里拖 Kobi 本体是「预显 + 80 px 提交」的设计要求，见文档 §2.1）
SC = []
def add(name, kind, target, fw_start, samples, hold=0, frames=45, pre=''):
    rel = samples[-1][0] + hold
    SC.append(dict(name=name, kind=kind, target=target, fw_start=fw_start, samples=samples, release=rel, frames=frames, pre=pre))
add('右拖进应用中心 · 慢拖过阈值后停住松手', 'desk', 'apps', (30, 200), line(0, 0, 0, 150, 0, 300), hold=120)
add('右拖进应用中心 · 快甩', 'desk', 'apps', (30, 200), line(0, 0, 0, 70, 0, 90))
add('左拖进 AI · 不到阈值回弹', 'desk', 'ai', (300, 200), line(0, 0, 0, -40, 0, 300), hold=120)
add('左拖进 AI · 过阈值', 'desk', 'ai', (300, 200), line(0, 0, 0, -90, 0, 240))
add('上推控制中心 · 快推', 'desk', 'control', (60, 220), line(0, 0, 0, 0, -110, 180))
add('上推控制中心 · 推一点又拉回', 'desk', 'control', (60, 220), line(0, 0, 0, 0, -100, 200) + line(230, 0, -100, 0, -40, 180)[1:], hold=0)
add('顶边下拉通知 · 拉到一半松手', 'nc_open', 'nc', (160, 4), line(0, 0, 0, 0, 110, 240))
add('顶边下拉通知 · 拉一点快速松手', 'nc_open', 'nc', (160, 4), line(0, 0, 0, 0, 50, 90))
add('通知中心上滑收起 · 慢', 'nc_close', 'nc', (100, 20), line(0, 0, 0, 0, -80, 400), hold=0)
add('通知中心上滑收起 · 小幅后放回', 'nc_close', 'nc', (100, 20), line(0, 0, 0, 0, -30, 300), hold=120)

def proto(sc):
    rel = [[t, 160 + x, 118 + y] for t, x, y in sc['samples']] if sc['kind'] == 'desk' else [[t, sc['fw_start'][0] + x, sc['fw_start'][1] + y] for t, x, y in sc['samples']]
    j = dict(kind=sc['kind'], target=sc['target'], samples=rel, release=sc['release'], frames=sc['frames'])
    fn = os.path.join(OUT, 'scen.json'); json.dump(j, open(fn, 'w'))
    if sc['kind'] == 'desk':   # Desk.begin 由第一次 drag 超过 12 px 时触发，与固件同
        pass
    return json.loads(subprocess.run(['node', os.path.join(ROOT, 'tools/parity/proto_trace.js'), SRC, fn], capture_output=True, text=True, check=True).stdout)

def fw(sc):
    x0, y0 = sc['fw_start']; S = sc['samples']
    s = BOOT
    if sc['kind'] == 'nc_close':   # 先把通知中心拉开
        s += 'press 160 4\nmove 160 30\nmove 160 120\nmove 160 200\nrelease\nwait 1200\n'
    # 时间线：press 推进 20 ms，move 推进 16 ms；每个样本在它的时刻 t_k 设置指针（先补 wait 再 move），与原型样本时刻一致
    s += f'press {x0} {y0}\nmark\n'; now = 20
    for k in range(1, len(S)):
        t, dx, dy = S[k]
        if t - now > 0: s += f'wait {t - now}\n'; now = t
        s += f'move {x0 + dx} {y0 + dy}\nmark\n'; now += 16
    if sc['release'] - now > 0: s += f'wait {sc["release"] - now}\n'
    s += 'mark\nrelease\nmark\n' + f'navtrace {sc["frames"]}\n'
    d = tempfile.mkdtemp(prefix='kpar_')
    try:
        open(os.path.join(d, 's.txt'), 'w').write(s)
        r = subprocess.run([SIM, os.path.join(d, 's.txt'), os.path.join(d, 'shots')], capture_output=True, text=True, timeout=110, cwd=ROOT, env=dict(os.environ, KOBI_SIM_DATA=os.path.join(d, 'data')))
    finally: shutil.rmtree(d, ignore_errors=True)
    rows = []
    for m in re.finditer(r'^(MARK|NAVP) t=(\d+) desk=(\S+) sheet=(\S+) top=(\S+)', r.stdout, re.M):
        rows.append(dict(k=m.group(1), t=int(m.group(2)), p=float(m.group(4) if sc['kind'] != 'desk' else m.group(3)), top=m.group(5)))
    return rows

def compare(sc, P, F):
    dist = DIST[sc['target']]
    # 跟手阶段：每个样本后原型的 p 与固件在该样本「move」之后的 p（MARK 行，按顺序一一对应；第一条 MARK 是按下）
    marks = [r for r in F if r['k'] == 'MARK']
    drag_p = [x for x in P if x['phase'] == 'drag']
    fdrag = marks[1:1 + len(drag_p)]
    def eff(p, kind): return 0 if p < 0 and kind != 'desk' else max(p, 0) if kind == 'desk' else p
    idle = 1.0 if sc['kind'] == 'nc_close' else 0.0   # 还没开始跟手时：原型报当前进度，固件报 -1（无进行中的手势）
    nz = lambda p: idle if p < 0 else p
    derr = [abs(nz(a['p']) - nz(b['p'])) * dist for a, b in zip(drag_p, fdrag)]
    # 松手后：原型每 16 ms 一帧；固件 NAVP 每 16 ms。两边都从松手时刻对齐；再允许 ±1 帧（16 ms）对齐，报告两者
    pa = [x['p'] for x in P if x['phase'] in ('release', 'anim')]
    rel_t = marks[-1]['t'] if marks else 0
    fa = [marks[-1]['p']] + [r['p'] for r in F if r['k'] == 'NAVP']
    def endp(seq):   # 动画结束后进度变成 -1（转场结束）→ 用终点替代
        out = []; lastv = 0
        for v in seq:
            if v < 0: v = out[-1] if out else 0
            out.append(v)
        return out
    pa, fa = endp(pa), endp(fa)
    # 固件转场结束后 desk=-1：终点取目标（1 进入 / 0 回弹）——用顶层页面判断
    n = min(len(pa), len(fa))
    def err(shift):
        e = []
        for i in range(n):
            j = i + shift
            if 0 <= j < len(fa): e.append(abs(pa[i] - fa[j]) * dist)
        return e
    raw = err(0); best = min((err(s) for s in (-1, 0, 1)), key=lambda e: max(e) if e else 0)
    p_end = pa[-1]; f_top = [r for r in F if r['k'] == 'NAVP'][-1]['top'] if F else '?'
    want_top = {'apps': 'apps', 'ai': 'ai', 'control': 'control', 'nc': 'notif'}[sc['target']]
    p_commit = p_end > .5; f_commit = f_top == want_top
    def settle(seq):
        for i in range(len(seq)):
            if all(abs(v - seq[-1]) * dist < .5 for v in seq[i:]): return i * 16
        return None
    return dict(name=sc['name'], dist=dist, drag_n=len(derr), drag_max=round(max(derr), 2) if derr else 0,
                anim_max_raw=round(max(raw), 2) if raw else 0, anim_rms_raw=round((sum(e * e for e in raw) / len(raw)) ** .5, 2) if raw else 0,
                anim_max_aligned=round(max(best), 2) if best else 0, proto_commit=p_commit, fw_commit=f_commit,
                proto_settle_ms=settle(pa), fw_settle_ms=settle(fa), release_v=P[[x['phase'] for x in P].index('release')].get('v'))

res = []
for sc in SC:
    P = proto(sc); F = fw(sc); res.append(compare(sc, P, F))
json.dump(res, open(os.path.join(OUT, 'parity.json'), 'w'), ensure_ascii=False, indent=1)
print('| 场景 | 行程 px | 跟手样本 | 跟手最大误差 px | 松手后最大误差 px（原始 / ±1 帧对齐） | RMS px | 结果（原型 / 固件） | 稳定时间 ms（原型 / 固件） |')
print('|---|---|---|---|---|---|---|---|')
bad = 0
for r in res:
    ok = r['drag_max'] <= 1 and r['anim_max_aligned'] <= 3 and r['proto_commit'] == r['fw_commit']
    bad += not ok
    print(f"| {r['name']} | {r['dist']} | {r['drag_n']} | {r['drag_max']} | {r['anim_max_raw']} / {r['anim_max_aligned']} | {r['anim_rms_raw']} | {'进入' if r['proto_commit'] else '回弹'} / {'进入' if r['fw_commit'] else '回弹'}{'' if ok else ' ✗'} | {r['proto_settle_ms']} / {r['fw_settle_ms']} |")
print(f'\n{len(res)} 个场景，超阈值 {bad} 个')
sys.exit(1 if bad else 0)
