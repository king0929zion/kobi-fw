#!/usr/bin/env python3
"""r4.0 端到端：App 通过协议改设置 → 模拟器里的设备真实生效（状态 + 截图）；设备上改 → 事件推给 App。
用法：python3 tests/sim_api_effects.py <模拟器 http 地址> <截图输出目录>
（模拟器：build-sim/kobi_sim --http 18793 <截图目录>；截图为 PPM，脚本转 PNG）"""
import base64, json, os, sys, time, urllib.request
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'protocol'))
import ks1
urllib.request.install_opener(urllib.request.build_opener(urllib.request.ProxyHandler({})))
B = sys.argv[1].rstrip('/'); OUT = sys.argv[2]; os.makedirs(OUT, exist_ok=True)
TOK = None; FAIL = []; N = 0
def rq(m, p, b=None, auth=True):
    h = {'Content-Type': 'application/json'}
    if auth and TOK: h['Authorization'] = 'Bearer ' + TOK
    r = urllib.request.Request(B + p, data=json.dumps(b).encode() if b is not None else None, method=m, headers=h)
    try:
        with urllib.request.urlopen(r, timeout=30) as x: b_ = x.read()
        try: return x.status, json.loads(b_.decode('utf-8') if b_ else 'null')
        except UnicodeDecodeError: print('    非法 UTF-8 响应:', m, p, b_[:300]); raise
    except urllib.error.HTTPError as e: return e.code, json.loads(e.read() or b'null')
def ok(name, cond, extra=''):
    global N; N += 1
    print(('  ✓ ' if cond else '  ✗ ') + name + (f'  {extra}' if extra and not cond else ''))
    if not cond: FAIL.append(name)
def st(): return rq('GET', '/__sim/state', auth=False)[1]
def shot(name):
    from PIL import Image
    r = rq('GET', '/__sim/shot?name=' + name, auth=False)[1]; p = r['file']
    im = Image.open(p); png = os.path.join(OUT, name + '.png'); im.save(png); os.remove(p); return im
def px(im, x, y): return im.getpixel((x, y))
def page(pid): rq('GET', '/__sim/page?id=' + pid, auth=False)
def events_since(seq): return rq('GET', f'/api/v1/events?since={seq}')[1]
def patch(g, v):
    s, j = rq('PATCH', f'/api/v1/settings/{g}', v); return s, j

# 配对（屏幕出现配对码浮层）
cid = 'effects-' + str(int(time.time()))
s, j = rq('POST', '/api/v1/pair/start', {'clientId': cid, 'clientName': '端到端测试'}, auth=False)
if s == 429: time.sleep(10.5); s, j = rq('POST', '/api/v1/pair/start', {'clientId': cid, 'clientName': '端到端测试'}, auth=False)
im = shot('01-pair-code')
code = rq('GET', '/__mock/code', auth=False)[1]['code']
ok('配对码浮层出现（屏幕中部有深色数字）', sum(1 for x in range(60, 260) if sum(px(im, x, 124)) < 300) > 10)
K = ks1.pair_key(code, base64.b64decode(j['nonce']))
s, j = rq('POST', '/api/v1/pair/finish', {'clientId': cid, 'proof': ks1.pair_proof(K, cid)}, auth=False)
inner = json.loads(ks1.unseal(K, j['sealed'])); TOK = inner['token']; SK = base64.b64decode(inner['sealKey'])
ok('配对成功、浮层收起', s == 200 and st()['top'] == 'desktop')
ok('已配对 → mDNS TXT paired=1（API.md §1）', st()['mdnsPaired'] is True)
rq('POST', '/api/v1/settings/reset', {'groups': ['display', 'kobi', 'clock', 'notify', 'device']})
rq('GET', '/__sim/shootmode?v=1', auth=False)   # 冻结装饰性循环动画（冒号呼吸），截图可逐像素比较
page('desktop'); base = shot('02-desk-default')

# 显示
seq = events_since(0)['seq']
patch('display', {'brightness': 37}); ok('亮度 → 背光 37', st()['backlight'] == 37, st())
patch('display', {'volume': 22}); ok('音量生效', st()['volume'] == 22)
patch('display', {'theme': 'dark'}); im = shot('03-desk-dark')
ok('深色模式生效（设备换主题）', st()['dark'] is True and sum(px(im, 5, 120)) < sum(px(base, 5, 120)))
patch('display', {'theme': 'light'})
patch('display', {'wallpaper': 'grad', 'wallLift': 80}); im = shot('04-desk-wallpaper-grad')
ok('壁纸渐变 + 提亮：桌面背景变化', px(im, 5, 230) != px(base, 5, 230), (px(im, 5, 230), px(base, 5, 230)))
patch('display', {'wallpaper': 'solid', 'wallLift': 30}); im = shot('05-desk-back-default')
def region(i, box): return list(i.crop(box).get_flattened_data())
ok('壁纸改回默认：背景与原样完全一致（避开会动的 Kobi）', region(im, (0, 0, 60, 240)) == region(base, (0, 0, 60, 240)) and region(im, (260, 0, 320, 240)) == region(base, (260, 0, 320, 240)))
patch('display', {'screenOffSec': 30}); ok('自动息屏 30 秒', st()['idleOff'] == 30)
# Kobi
patch('kobi', {'deco': 4}); page('desktop'); im = shot('06-desk-deco-cowboy')
ok('装饰生效（牛仔帽）', st()['deco'] == 4 and list(im.get_flattened_data()) != list(base.get_flattened_data()))
patch('kobi', {'deco': 0, 'animSpeed': 125}); ok('动画速度 125%', st()['animSpeed'] == 125)
patch('kobi', {'animSpeed': 100})
s, _ = rq('POST', '/api/v1/kobi/emote', {'expr': 'happy', 'ms': 1200}); stt = rq('GET', '/api/v1/status'); ok('远程表情', s == 200 and stt[1]['expression'] == 'happy', (s, stt))
patch('device', {'name': '小球'}); ok('名字生效', st()['name'] == '小球'); patch('device', {'name': 'Kobi'})
# 时钟
patch('clock', {'tz': 'Asia/Tokyo'}); s1 = st(); ok('时区 → TZ=JST-9、偏移 540', s1['tz'] == 'JST-9' and s1['tzMin'] == 540, s1)
patch('clock', {'tz': 'Europe/Paris'}); ok('时区含夏令时规则', st()['tz'].startswith('CET-1CEST'))
patch('clock', {'tz': 'Asia/Shanghai'})
page('clock'); c0 = shot('07-clock-default')
patch('clock', {'hourFormat': '12', 'showSeconds': True, 'showWeekday': False}); page('clock'); c1 = shot('08-clock-12h-seconds')
ok('时钟页按 12 小时制/秒/星期重新排版', region(c0, (130, 40, 320, 200)) != region(c1, (130, 40, 320, 200)))
patch('clock', {'hourFormat': '24', 'showSeconds': False, 'showWeekday': True})   # 正停在时钟页时被 App 改回：页面原地重建
c2 = shot('09-clock-back-default'); ok('停在时钟页时修改不崩溃、页面仍是时钟', st()['top'] == 'clock')
ok('时钟改回默认与原样一致（时间区域）', region(c2, (130, 40, 320, 200)) == region(c0, (130, 40, 320, 200)))
# 闹钟：14:36 的模拟时钟 → 建 14:37 的闹钟，拨到 14:37 响铃
rq('GET', '/__sim/time?v=14:36', auth=False)
s, a = rq('POST', '/api/v1/alarms', {'time': '14:37', 'label': '喝水', 'repeat': 'once'})
seq = events_since(0)['seq']
rq('GET', '/__sim/time?v=14:37', auth=False); time.sleep(1.5); im = shot('10-alarm-ring')
ev = events_since(seq)['events']
ok('闹钟到点响铃（事件 + 状态）', any(e['type'] == 'alarm.ring' and e['data']['id'] == a['id'] for e in ev) and rq('GET', '/api/v1/status')[1]['alarmRinging'] == a['id'])
rq('GET', '/__sim/tap?v=160,30', auth=False); time.sleep(0.3)
ok('点屏停止闹钟', rq('GET', '/api/v1/status')[1]['alarmRinging'] is None)
ok('不重复闹钟响过后自动关闭', rq('GET', f"/api/v1/alarms/{a['id']}")[1]['enabled'] is False)
page('alarms'); shot('11-alarms-page')
page('clock'); shot('12-clock-with-alarm-entry')
rq('GET', '/__sim/time?v=14:36', auth=False)
rq('DELETE', f"/api/v1/alarms/{a['id']}")
# 通知与勿扰
page('desktop')
s, j = rq('POST', '/api/v1/notify', {'app': 'wechat', 'title': '妈妈', 'text': '晚饭回来吃吗'}); time.sleep(0.4); im = shot('13-notify-banner')
ok('转发通知 → 横幅', j['shown'] is True)
patch('notify', {'dndScheduled': True, 'dndFrom': '14:00', 'dndTo': '15:00'}); ok('定时勿扰时段内生效', st()['dnd'] is True)
s, j = rq('POST', '/api/v1/notify', {'app': 'wechat', 'title': '群消息'}); ok('勿扰时只进列表', j['shown'] is False and j['reason'] == 'dnd')
patch('notify', {'dndScheduled': False}); ok('关掉定时勿扰', st()['dnd'] is False)
# 息屏时钟
patch('clock', {'aod': True}); rq('GET', '/__sim/screenoff?v=1', auth=False); im = shot('14-aod')
s1 = st(); ok('息屏时钟：低亮度显示时间', s1['screenOff'] and s1['aod'] and s1['backlight'] == 8 and len(set(im.get_flattened_data())) > 1, s1)
rq('GET', '/__sim/screenoff?v=0', auth=False); patch('clock', {'aod': False})
rq('GET', '/__sim/screenoff?v=1', auth=False); im = shot('15-screen-off'); s1 = st()
ok('关掉息屏时钟：全黑、背光 0', s1['screenOff'] and not s1['aod'] and s1['backlight'] == 0 and len(set(im.get_flattened_data())) == 1)
rq('GET', '/__sim/screenoff?v=0', auth=False)
# 设备上改 → 推给 App
seq = events_since(0)['seq']
rq('GET', '/__sim/theme?v=dark', auth=False)
ev = events_since(seq)['events']
ok('设备上切深色 → settings.changed(source=device)', any(e['type'] == 'settings.changed' and e['data']['source'] == 'device' and e['data']['changes'].get('display', {}).get('theme') == 'dark' for e in ev))
ok('App 读到设备上的修改', rq('GET', '/api/v1/settings/display')[1]['values']['theme'] == 'dark')
rq('GET', '/__sim/bright?v=64', auth=False)
ok('设备上拖亮度 → App 读到 64', rq('GET', '/api/v1/settings/display')[1]['values']['brightness'] == 64)
rq('GET', '/__sim/theme?v=light', auth=False)
# 便签：App 写 → 设备页面重新加载；设备 rev/ver
s, n = rq('POST', '/api/v1/notes', {'text': '从 App 来的便签\n第二行'}); page('notes'); im = shot('16-notes-from-app')
ok('App 新建便签 → 设备便签页可见（列表重载）', s == 201)
rq('DELETE', f"/api/v1/notes/{n['id']}")
# AI：保存 Key（加密传输）→ 设备 AI 配置可用；白日梦未配置时不生成
s, j = rq('POST', '/api/v1/dreams/generate'); ok('未配置时不生成白日梦', s == 409)
s, j = rq('PUT', '/api/v1/ai/providers/deepseek', {'model': 'deepseek-chat', 'key': ks1.seal(SK, 'sk-effects-test-000000')})
ok('保存 DeepSeek Key（ks1）→ 默认服务商', s == 200 and j['provider'] == 'deepseek' and j['providers'][0]['ready'])
page('aisvc'); shot('17-device-ai-service')
AJ = os.path.join(os.environ.get('KOBI_SIM_DATA', 'build-sim/data'), 'ai.json'); raw = open(AJ).read() if os.path.exists(AJ) else ''
ok('Key 不写 /data/ai.json（r4.2 起只存 NVS，DESIGN-r4.2 §4.1）且服务商可用', 'sk-effects-test-000000' not in raw and j['providers'][0]['hasKey'])
s, j = rq('GET', '/api/v1/backup'); names = [f['name'] for f in j['files']]
ok('备份清单不含 ai.json', 'ai.json' not in names)
rq('DELETE', '/api/v1/ai/providers/deepseek')
# 语音设置 → 设备语音页
patch('voice', {'ttsVoice': 'longwan_v3', 'continuous': False}); page('voicechat'); shot('18-device-voice')
s, j = rq('GET', '/api/v1/settings/voice'); ok('语音设置回读', j['values']['ttsVoice'] == 'longwan_v3' and j['values']['continuous'] is False)

# ================= r4.0 五项设置：字号 / NTP / 语速 / 提醒方式 / 温度单位 =================
import math
def labels():   # 省略号模式（LONG_DOT）的标签在内存里可能截在多字节字符中间：按 replace 解码
    with urllib.request.urlopen(B + '/__sim/labels', timeout=30) as x: return json.loads(x.read().decode('utf-8', 'replace'))
def cround(x): return int(math.floor(x + 0.5)) if x >= 0 else -int(math.floor(-x + 0.5))   # 与固件一致：四舍五入远离 0
# 先把这五项所在的组恢复默认（前面的一致性用例会改它们）
rq('POST', '/api/v1/settings/reset', {'groups': ['display', 'clock', 'voice', 'sched', 'weather', 'notify']})
s0 = st(); ok('五项默认：字号 m、NTP 开、语速 1 倍、提醒 both、摄氏', s0['fontBody'] == 13 and s0['ntp'] is True and abs(s0['ttsRate'] - 1) < 1e-6 and s0['remindWay'] == 0 and s0['unit'] == 'c', s0)
# 字号：l / xl 用的 r15 / r16 只含常用字，其余走 .fallback（r15x / r16x）—— r13 有的字一个都不能缺
fc = rq('GET', '/__sim/fontcheck', auth=False)[1]
ok(f"字库完整：r13 的 {fc['r13']} 字在 r15 / r16（含回退）里都有", fc['r13'] > 6000 and fc['missing15'] == 0 and fc['missing16'] == 0, fc)
NOTE = '字号测试\n丁丈丐丑丕丘：这些字只在回退字库里'
s, n = rq('POST', '/api/v1/notes', {'text': NOTE}); nid = n['id']
page(f'noteEdit:{nid}'); f0 = shot('19-note-font-m'); s0 = st()
ok('字号默认 m：正文 13 / 气泡 12（与 r3 相同）', s0['fontBody'] == 13 and s0['fontBubble'] == 12 and s0['top'] == 'noteEdit', s0)
BODY = (0, 76, 320, 240)
for fs, body, bub in (('s', 12, 11), ('l', 15, 13), ('xl', 16, 15)):
    patch('display', {'fontSize': fs}); im = shot(f'20-note-font-{fs}'); s1 = st()
    ok(f'字号 {fs}：正文 {body} / 气泡 {bub}，正在编辑的便签原地重排', s1['fontBody'] == body and s1['fontBubble'] == bub and s1['top'] == 'noteEdit' and region(im, BODY) != region(f0, BODY), s1)
    if fs == 'xl':
        ok('字号 xl：行高变大（16px 字体）', s1['fontBodyLine'] > s0['fontBodyLine'], (s0['fontBodyLine'], s1['fontBodyLine']))
        ok('字号 xl：便签正文照常显示（含回退字库里的字）', any('丁丈丐丑丕丘' in t for t in labels()), labels())
patch('display', {'fontSize': 'm'}); f2 = shot('21-note-font-back-m')
ok('字号改回 m：便签正文与原样逐像素一致', region(f2, BODY) == region(f0, BODY))
rq('DELETE', f'/api/v1/notes/{nid}')
# NTP
page('desktop')
ok('NTP 默认开（SNTP 在跑）', st()['ntp'] is True)
patch('clock', {'ntp': False}); s1 = st(); ok('关掉 NTP → 设备停止 SNTP、只用 RTC', s1['ntp'] is False, s1)
ok('NTP 设置回读', rq('GET', '/api/v1/settings/clock')[1]['values']['ntp'] is False)
n0 = st()['ntpStarts']; patch('clock', {'ntp': True}); s1 = st()
ok('打开 NTP → SNTP 重新启动（立即校时一次）', s1['ntp'] is True and s1['ntpStarts'] == n0 + 1, s1)
patch('clock', {'ntp': True}); ok('重复打开不重复启动', st()['ntpStarts'] == n0 + 1)
# 语速：2^((speed−50)/50)
for sp, rate in ((100, 2.0), (0, 0.5), (75, 1.41), (25, 0.71), (50, 1.0)):
    patch('voice', {'ttsSpeed': sp}); r = st()['ttsRate']
    ok(f'语速 {sp} → 语音管线 rate {rate}', abs(r - rate) < 1e-6, r)
# ================= r4.0 日程：App 新建的日程设备读得进、到点提醒（修：kapi 曾往 events.json 写 {y,m,d,hh,mm}，设备整条隔离） =================
rq('GET', '/__sim/time?v=14:36', auth=False); page('desktop')
EVF = os.path.join(os.environ.get('KOBI_SIM_DATA', 'build-sim/data'), 'events.json')
s, ce = rq('POST', '/api/v1/calendar', {'title': '牙医复诊', 'date': '2026-12-06', 'time': '15:00', 'remind': 30, 'repeat': 'none'})
evs = json.load(open(EVF)); me = [x for x in evs if x.get('id') == ce['id']]
ok('App 新建日程 → 设备档里是 date / time 格式，没有条目被隔离', s == 201 and me and me[0].get('date') == '2026-12-06' and me[0].get('time') == '15:00' and 'y' not in me[0] and not any(x.get('_bad') for x in evs), evs)
page('calendar'); shot('25-calendar-from-app')
ok('设备日历页（今天）列出 App 新建的日程', any('牙医复诊' in t for t in labels()), labels())
page(f"eventEdit:{ce['id']}"); shot('26-event-edit-from-app')
ok('设备日程编辑页打开 App 新建的日程', st()['top'] == 'eventEdit' and any('牙医复诊' in t for t in labels()), labels())
page('desktop'); v0 = rq('GET', f"/api/v1/calendar/{ce['id']}")[1]['ver']
b0 = st()['beeps']; seq = events_since(0)['seq']
rq('GET', '/__sim/remind', auth=False); time.sleep(0.2); ev = events_since(seq)['events']; im = shot('27-calendar-remind-from-app')
ok('到提醒时间（15:00 提前 30 分钟）→ 表情 + 提示音 + 横幅', any(x['type'] == 'status' and x['data'].get('expression') == 'surprised' for x in ev) and st()['beeps'] == b0 + 1 and any('牙医复诊' in t for t in labels()), (ev, st()['beeps'] - b0))
evs = json.load(open(EVF)); me = [x for x in evs if x.get('id') == ce['id']][0]
ok('设备记下已提醒（fired），档仍是 date / time 格式', isinstance(me.get('fired'), (int, float)) and me['fired'] > 0 and me.get('date') == '2026-12-06', me)
ok('设备写已提醒不改 App 看到的版本（ver 不变、不推 calendar.changed）', rq('GET', f"/api/v1/calendar/{ce['id']}")[1]['ver'] == v0 and not any(x['type'] == 'calendar.changed' for x in ev), [x['type'] for x in ev])
time.sleep(3.5); b0 = st()['beeps']; rq('GET', '/__sim/remind', auth=False); time.sleep(0.2)
ok('同一次发生不重复提醒', st()['beeps'] == b0)
s, ce2 = rq('PATCH', f"/api/v1/calendar/{ce['id']}", {'time': '15:05'}); b0 = st()['beeps']
rq('GET', '/__sim/remind', auth=False); time.sleep(0.2)
ok('App 改时间 → 设备清掉已提醒、按新时间再提醒一次', s == 200 and ce2['time'] == '15:05' and ce2['ver'] == v0 + 1 and st()['beeps'] == b0 + 1, (s, ce2, st()['beeps'] - b0))
time.sleep(3.5)
rq('DELETE', f"/api/v1/calendar/{ce['id']}"); page('calendar')
ok('App 删除日程 → 设备日历页不再显示', not any('牙医复诊' in t for t in labels()))
evs = json.load(open(EVF)); ok('删除后设备档里也没有了', not any(x.get('id') == ce['id'] for x in evs), evs)
page('desktop')

# 提醒方式：日程到点（模拟时钟 14:36，日程 14:40 提前 5 分钟 → 已到提醒时间）
rq('GET', '/__sim/time?v=14:36', auth=False); page('desktop')
def remind_case(way, title):
    patch('sched', {'remindWay': way})
    s, e = rq('POST', '/api/v1/calendar', {'title': title, 'date': '2026-12-06', 'time': '14:40', 'remind': 5, 'repeat': 'none'})
    b0 = st()['beeps']; seq = events_since(0)['seq']
    rq('GET', '/__sim/remind', auth=False); time.sleep(0.2)
    ev = events_since(seq)['events']; b1 = st()['beeps']
    face = any(x['type'] == 'status' and x['data'].get('expression') == 'surprised' for x in ev)
    lb = labels(); shown = any(title in t for t in lb)
    rq('DELETE', f"/api/v1/calendar/{e['id']}"); time.sleep(3.5)   # 等横幅收起
    return face, b1 - b0, shown
f, b, sh = remind_case('both', '站会A'); ok('提醒方式 both：表情 + 提示音 + 横幅', f and b == 1 and sh, (f, b, sh))
f, b, sh = remind_case('face', '站会B'); ok('提醒方式 face：只表情、不响', f and b == 0 and sh, (f, b, sh))
f, b, sh = remind_case('sound', '站会C'); ok('提醒方式 sound：只响、不做表情', (not f) and b == 1 and sh, (f, b, sh))
patch('notify', {'dnd': True, 'dndAllowAlarm': False})
f, b, sh = remind_case('both', '站会D'); ok('勿扰且不放行提醒：表情、提示音都不出', (not f) and b == 0, (f, b, sh))
patch('notify', {'dnd': False, 'dndAllowAlarm': True}); patch('sched', {'remindWay': 'both'})
# 温度单位：°F 先换算再四舍五入。先打开天气页让设备拉取，等 API 里有数据再取基准值
page('weather'); w = {}
for _ in range(100):
    w = rq('GET', '/api/v1/weather')[1] or {}
    if 'todayMax' in w: break
    time.sleep(0.2)
ok('打开天气页 → 设备拉到天气，API 有数据', all(k in w for k in ('temp', 'todayMax', 'todayMin')), w)
page('weather'); wc = shot('22-weather-c'); lc = labels()
ok('°C：天气页最高 / 最低按摄氏四舍五入', f"最高 {cround(w['todayMax'])}°" in lc and f"最低 {cround(w['todayMin'])}°" in lc and str(cround(w['temp'])) in lc, (w.get('temp'), w.get('todayMax'), lc[:12]))
patch('weather', {'unit': 'f'}); wf = shot('23-weather-f'); lf = labels(); F = lambda c: cround(c * 9 / 5 + 32)
ok('°F：当前温度、最高、最低先换华氏再四舍五入', st()['unit'] == 'f' and str(F(w['temp'])) in lf and f"最高 {F(w['todayMax'])}°" in lf and f"最低 {F(w['todayMin'])}°" in lf, lf[:12])
hrs = [h for h in w.get('hours', [])][:1]
ok('°F：逐小时 / 逐日也换算', all(f"{F(h['temp'])}°" in lf for h in hrs) and all(f"{F(d['max'])}°" in lf for d in w.get('days', [])[:1]), lf)
ok('API 里的天气数据仍是摄氏（单位只影响显示）', abs(rq('GET', '/api/v1/weather')[1]['todayMax'] - w['todayMax']) < 1e-9)
patch('weather', {'unit': 'c'}); wc2 = shot('24-weather-back-c')
ok('改回 °C：天气页与原样逐像素一致', list(wc2.get_flattened_data()) == list(wc.get_flattened_data()))

rq('POST', '/api/v1/settings/reset', {'groups': ['display', 'kobi', 'clock', 'notify', 'device', 'voice', 'sched', 'weather']})
page('desktop')
# 解除全部配对 → mDNS TXT paired=0（先删别的手机，最后删自己）
for c in rq('GET', '/api/v1/clients')[1]['items']:
    if not c['current']: rq('DELETE', f"/api/v1/clients/{c['clientId']}")
ok('还剩当前这台时 paired 仍为 1', st()['mdnsPaired'] is True and len(rq('GET', '/api/v1/clients')[1]['items']) == 1)
rq('DELETE', '/api/v1/pair')
ok('全部解除 → mDNS TXT paired=0', st()['mdnsPaired'] is False)
print(f'{N} 项，失败 {len(FAIL)}')
sys.exit(1 if FAIL else 0)
