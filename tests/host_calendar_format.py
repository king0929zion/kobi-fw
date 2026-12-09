#!/usr/bin/env python3
"""r4.0 日程文件格式（主机端 kapi + 设备解析器）：
App 经协议写的 events.json 必须能被设备的 sch_parse 读进来（不被隔离）；r4.0-wip 写过的旧格式 {y,m,d,hh,mm}、
被设备隔离过（_bad）的旧条目要恢复；真正坏的条目继续隔离、不给 App 看；设备写 fired / 换键顺序不改 ver。
用法：python3 tests/host_calendar_format.py <test_api_dbg 路径> <端口> <数据目录>（脚本自己起停 serve）"""
import base64, json, os, re, shutil, socket, subprocess, sys, time, urllib.request
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'protocol'))
import ks1
urllib.request.install_opener(urllib.request.build_opener(urllib.request.ProxyHandler({})))
EXE, PORT, DIR = sys.argv[1], int(sys.argv[2]), sys.argv[3]
B = f'http://127.0.0.1:{PORT}'; EV = os.path.join(DIR, 'events.json')
N = 0; FAIL = []; TOK = None
def ok(name, cond, extra=''):
    global N; N += 1
    print(('  ✓ ' if cond else '  ✗ ') + name + (f'  {extra}' if extra and not cond else ''))
    if not cond: FAIL.append(name)
def rq(m, p, b=None, auth=True):
    h = {'Content-Type': 'application/json'}
    if auth and TOK: h['Authorization'] = 'Bearer ' + TOK
    r = urllib.request.Request(B + p, data=json.dumps(b).encode() if b is not None else None, method=m, headers=h)
    try:
        with urllib.request.urlopen(r, timeout=10) as x: return x.status, json.loads(x.read() or b'null')
    except urllib.error.HTTPError as e: return e.code, json.loads(e.read() or b'null')
def schcheck():
    return json.loads(subprocess.run([EXE, 'schcheck', EV], capture_output=True, text=True, check=True).stdout)
def raw(): return json.load(open(EV))
def write(a): open(EV, 'w').write(json.dumps(a, ensure_ascii=False))

Y = time.localtime().tm_year
shutil.rmtree(DIR, ignore_errors=True); os.makedirs(DIR)
# 预置：r4.0-wip 的 kapi 写的旧格式（1 号已被设备读档隔离、带 _bad；2 号还没被设备读过）、真正坏的 3 号、协议写法 repeat 的 4 号
write([
    {"title": "旧格式已隔离", "remind": 5, "repeat": 2, "y": Y, "m": 12, "d": 20, "hh": 9, "mm": 5, "fired": -1, "id": 1, "_bad": True},
    {"title": "旧格式", "remind": -1, "repeat": 0, "y": Y + 1, "m": 1, "d": 2, "hh": 18, "mm": 30, "fired": -1, "id": 2},
    {"id": 3, "title": "坏日期", "date": f"{Y}-02-30", "time": "10:00", "_bad": True},
    {"id": 4, "title": "协议 repeat", "date": f"{Y}-12-24", "time": "20:00", "remind": 0, "repeat": "daily", "fired": -1},
])
c0 = schcheck(); ok('设备解析器直接读旧格式：1、2、4 有效，3 隔离', c0['valid'] == 3 and c0['bad'] == 1 and sorted(c0['ids']) == [1, 2, 4], c0)
P = subprocess.Popen([EXE, 'serve', str(PORT), DIR], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    for _ in range(100):
        s = socket.socket(); s.settimeout(.2)
        if s.connect_ex(('127.0.0.1', PORT)) == 0: s.close(); break
        time.sleep(.1)
    cid = 'calfmt-host'
    s, j = rq('POST', '/api/v1/pair/start', {'clientId': cid, 'clientName': '日程格式'}, auth=False)
    code = rq('GET', '/__mock/code', auth=False)[1]['code']
    K = ks1.pair_key(code, base64.b64decode(j['nonce']))
    s, j = rq('POST', '/api/v1/pair/finish', {'clientId': cid, 'proof': ks1.pair_proof(K, cid)}, auth=False)
    TOK = json.loads(ks1.unseal(K, j['sealed']))['token']
    s, L = rq('GET', '/api/v1/calendar'); items = {x['id']: x for x in L['items']}
    ok('App 列表：旧格式 1、2 与 4 可见，坏的 3 不给 App', s == 200 and sorted(items) == [1, 2, 4], sorted(items))
    ok('旧格式 1 号读出 date / time / remind / repeat', items.get(1, {}).get('date') == f'{Y}-12-20' and items[1]['time'] == '09:05' and items[1]['remind'] == 5 and items[1]['repeat'] == 'weekly', items.get(1))
    ok('旧格式 2 号读出', items.get(2, {}).get('date') == f'{Y + 1}-01-02' and items[2]['time'] == '18:30' and items[2]['repeat'] == 'none', items.get(2))
    ok('协议写法 repeat "daily" 读成 daily', items.get(4, {}).get('repeat') == 'daily', items.get(4))
    ok('隔离的坏条目 GET 单条 404', rq('GET', '/api/v1/calendar/3')[0] == 404)
    ok('隔离的坏条目不能改', rq('PATCH', '/api/v1/calendar/3', {'title': 'x'})[0] == 404)
    # App 新建：文件里是设备格式
    s, e = rq('POST', '/api/v1/calendar', {'title': '新日程', 'date': f'{Y}-12-31', 'time': '07:05', 'remind': 10, 'repeat': 'monthly'})
    nid = e['id']; f = {x['id']: x for x in raw()}
    ok('App 新建 → 201，回读 date / time 原样', s == 201 and e['date'] == f'{Y}-12-31' and e['time'] == '07:05' and e['repeat'] == 'monthly' and e['remind'] == 10, e)
    ok('文件里存 date / time 字符串、repeat 0..3、没有 y/m/d/hh/mm', f[nid].get('date') == f'{Y}-12-31' and f[nid].get('time') == '07:05' and f[nid].get('repeat') == 3 and not any(k in f[nid] for k in ('y', 'm', 'd', 'hh', 'mm')), f[nid])
    ok('写档时旧格式一并换成设备格式、1 号去掉 _bad、3 号仍隔离', all(isinstance(x.get('date'), str) and 'y' not in x for x in raw()) and '_bad' not in f[1] and f[3].get('_bad') is True, f)
    c1 = schcheck(); ok('设备 sch_parse 读 App 写的档：除 3 号外全部有效、没有新增隔离', c1['valid'] == 4 and c1['bad'] == 1 and sorted(c1['ids']) == [1, 2, 4, nid], c1)
    ev = dict(zip(c1['ids'], c1['ev'])); ok('设备读到的新日程字段正确', ev.get(nid) == [Y, 12, 31, 7, 5, 10, 3], ev.get(nid))
    # 设备到点写 fired：不改 ver；之后只改标题保留 fired，改时间清掉 fired
    v0 = rq('GET', f'/api/v1/calendar/{nid}')[1]['ver']
    a = raw(); [x.update(fired=123456) for x in a if x['id'] == nid]; write(a)
    ok('设备写 fired 不算内容变化（ver 不变）', rq('GET', f'/api/v1/calendar/{nid}')[1]['ver'] == v0)
    s, e = rq('PATCH', f'/api/v1/calendar/{nid}', {'title': '新日程改名'}); f = {x['id']: x for x in raw()}
    ok('只改标题：ver+1，保留已提醒标记', s == 200 and e['ver'] == v0 + 1 and f[nid].get('fired') == 123456, (s, e, f.get(nid)))
    s, e = rq('PATCH', f'/api/v1/calendar/{nid}', {'time': '08:00'}); f = {x['id']: x for x in raw()}
    ok('改时间：重置已提醒标记为当时分钟（r4.1：之前的发生不算错过）、文件 time 更新', s == 200 and f[nid].get('fired', 0) > 123456 and f[nid].get('time') == '08:00', f.get(nid))
    s, e = rq('PATCH', f'/api/v1/calendar/{nid}', {'date': f'{Y}-12-30'}); f = {x['id']: x for x in raw()}
    ok('改日期：文件 date 更新', s == 200 and f[nid].get('date') == f'{Y}-12-30' and f[nid].get('fired', 0) > 123456, f.get(nid))
    # 设备整档重写（sch_to_json 的键顺序与 kapi 不同）：ver 不变
    L0 = {x['id']: x['ver'] for x in rq('GET', '/api/v1/calendar')[1]['items']}
    write([dict(reversed(list(x.items()))) for x in raw()])
    L1 = {x['id']: x['ver'] for x in rq('GET', '/api/v1/calendar')[1]['items']}
    ok('设备整档重写（键顺序不同）不改任何 ver', L0 == L1, (L0, L1))
    s, e = rq('PUT', f'/api/v1/calendar/{nid}', {'title': '整体替换', 'date': f'{Y}-12-29', 'time': '23:59'})
    f = {x['id']: x for x in raw()}
    ok('PUT 整体替换：文件仍是设备格式、remind / repeat 回默认', s == 200 and f[nid].get('date') == f'{Y}-12-29' and f[nid].get('time') == '23:59' and f[nid].get('remind') == -1 and f[nid].get('repeat') == 0 and 'y' not in f[nid], f.get(nid))
    c2 = schcheck(); ok('最终文件：设备解析全部有效（坏的 3 号仍隔离）', c2['valid'] == 4 and c2['bad'] == 1, c2)
finally:
    P.terminate(); P.wait()
print(f'{N} 项，失败 {len(FAIL)}')
sys.exit(1 if FAIL else 0)
