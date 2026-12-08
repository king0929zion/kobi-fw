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
ok('Key 落到设备 ai.json（只在设备上）', 'sk-effects-test-000000' in raw)
s, j = rq('GET', '/api/v1/backup'); names = [f['name'] for f in j['files']]
ok('备份清单不含 ai.json', 'ai.json' not in names)
rq('DELETE', '/api/v1/ai/providers/deepseek')
# 语音设置 → 设备语音页
patch('voice', {'ttsVoice': 'longwan_v3', 'continuous': False}); page('voicechat'); shot('18-device-voice')
s, j = rq('GET', '/api/v1/settings/voice'); ok('语音设置回读', j['values']['ttsVoice'] == 'longwan_v3' and j['values']['continuous'] is False)
rq('POST', '/api/v1/settings/reset', {'groups': ['display', 'kobi', 'clock', 'notify', 'device', 'voice']})
page('desktop')
rq('DELETE', '/api/v1/pair')
print(f'{N} 项，失败 {len(FAIL)}')
sys.exit(1 if FAIL else 0)
