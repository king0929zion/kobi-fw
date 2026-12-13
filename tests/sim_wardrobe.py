#!/usr/bin/env python3
"""End-to-end authenticated wardrobe round trip against the native LVGL simulator."""
import base64
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import json
import os
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'protocol'))
from ks1 import pair_key, pair_proof, unseal

PORT = int(os.environ.get('KOBI_SIM_PORT', '37557'))
OUT = ROOT / 'build-sim' / 'wardrobe-shots'
SIM = Path(os.environ.get('KOBI_SIM_BIN', str(ROOT / 'build-sim/kobi_sim')))
OUT.mkdir(parents=True, exist_ok=True)
url = f'http://127.0.0.1:{PORT}'
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
token = None

def req(method, path, body=None, expect=200, bearer=None):
    headers = {'Content-Type': 'application/json', 'X-Kobi-Proto': '1.3'}
    auth = token if bearer is None else bearer
    if auth:
        headers['Authorization'] = f'Bearer {auth}'
    data = json.dumps(body, ensure_ascii=False, separators=(',', ':')).encode() if body is not None else None
    try:
        r = opener.open(urllib.request.Request(url+path, data, headers, method=method), timeout=5)
    except urllib.error.HTTPError as e:
        r = e
    with r:
        reply = json.load(r)
        if isinstance(expect, tuple):
            assert r.code in expect, (method, path, r.code, reply)
            return r.code, reply
        assert r.code == expect, (method, path, r.code, reply)
        return reply

def start(data):
    p = subprocess.Popen([SIM, '--http', str(PORT), OUT], env=dict(os.environ, KOBI_SIM_DATA=data), cwd=ROOT)
    for _ in range(50):
        try:
            req('GET','/api/v1/hello')
            return p
        except OSError:
            assert p.poll() is None, 'simulator stopped'
            time.sleep(.1)
    p.terminate()
    raise AssertionError('simulator did not listen')

def stop(p):
    p.terminate()
    p.wait(timeout=6)

def pair(cid='simulator-test-wardrobe'):
    global token
    token = None
    req('POST', '/__mock/pairwindow', {})
    session = req('POST', '/api/v1/pair/start', {'clientId':cid, 'clientName':'Wardrobe test'})
    nonce = base64.b64decode(session['nonce'])
    key = pair_key(req('GET','/__mock/code')['code'], nonce)
    paired = req('POST', '/api/v1/pair/finish', {'clientId':cid, 'proof':pair_proof(key, cid)})
    token = json.loads(unseal(key, paired['sealed']))['token']

def pixels(image):
    return image.get_flattened_data() if hasattr(image, 'get_flattened_data') else list(image.getdata())

def screenshot(name):
    req('GET', f'/__sim/shot?name={name}')
    return Image.open(OUT / f'{name}.ppm').convert('RGB')

# Synthetic test upload. No personal images are used.
RGB = bytearray()
A = bytearray()
for y in range(64):
    for x in range(64):
        rr = ((x-31.5)/31.5)**2 + ((y-31.5)/31.5)**2
        r,g,b = (228,250,228) if rr > .70 else (53,174,127)
        if 20 < x < 42 and 20 < y < 43 and abs(x-31) + abs(y-32) < 13:
            r,g,b = (245,209,113)
        RGB += (((r>>3)<<11) | ((g>>2)<<5) | (b>>3)).to_bytes(2,'little')
        A.append(255 if rr <= .91 else 0)
enc = base64.b64encode(RGB+A).decode()
item = {'name':'测试胸针','x':27,'y':-42,'width':137,'rotation':-17,'bitmap':enc}
path = '/api/v1/wardrobe'
samples = []
with tempfile.TemporaryDirectory(prefix='kobi-sim-wardrobe-') as data:
    sim = start(data)
    try:
        req('GET', path, expect=401)
        pair()
        caps = req('GET','/api/v1/capabilities')['features']
        assert caps['wardrobe'] and caps['wardrobeRev']
        assert req('GET', path) == {'rev':1, 'active': None, 'items': []}
        bare = screenshot('bare')
        status = req('PUT', path+'/items/0', item)
        assert status['active'] is None and len(status['items']) == 1 and 'bitmap' not in status['items'][0]
        assert req('GET', path+'/items/0') == item
        assert req('PUT', path+'/active', {'slot':0})['active'] == 0
        colored = screenshot('active')
        spr = colored.crop((125,73,209,147))
        assert sum(1 for r,g,b in pixels(spr) if g > 115 and g > 2*r and g > b+20) > 100
        # Preserve a large part of the original white eye glyphs inside the sticker.
        def eye(px):
            r,g,b = px
            return r>227 and g>227 and b>228
        eye_roi = (161,82,198,118)
        assert sum(1 for a,b in zip(pixels(bare.crop(eye_roi)), pixels(colored.crop(eye_roi))) if eye(a) and eye(b)) > 20
        samples += [('Built-in fallback', bare), ('Custom accessory', colored)]
        before = req('GET', path)['rev']
        left_token = token
        time.sleep(10.2)  # Existing pair-start rate limit is 10s across clients.
        pair('simulator-test-wardrobe-2')
        right_token = token
        edits = [dict(item, name='左边修改'), dict(item, name='右边修改')]
        def edit(i):
            return req('PUT', path+'/items/0', dict(edits[i], ifRev=before),
                       expect=(200,409), bearer=(left_token,right_token)[i])
        with ThreadPoolExecutor(2) as pool:
            results = list(pool.map(edit, range(2)))
        assert sorted(rc for rc, _ in results) == [200,409], results
        item = edits[0 if results[0][0] == 200 else 1]
        stale = next(body for rc, body in results if rc == 409)
        assert stale['error']['code'] == 'conflict' and stale['current']['rev'] == before + 1
        assert req('GET', path+'/items/0') == item
        req('PUT', path+'/active', {'slot': None, 'ifRev':before}, expect=409)
        req('DELETE', path+f'/items/0?ifRev={before}', expect=409)
        req('GET', '/__sim/page?id=deco')
        menu = screenshot('board-settings')  # active hand-drawn piece opens its shelf
        req('GET', '/__sim/tap?v=159,20')  # Daily
        req('GET', '/__sim/tap?v=160,64')  # daily None: do not erase the drawing
        assert req('GET', path)['active'] is None
        assert req('GET', path+'/items/0') == item
        req('GET', '/__sim/tap?v=294,20')  # Hand-drawn, same wardrobe
        req('GET', '/__sim/tap?v=170,66')  # rewear the actual synced piece on the device
        on_board = req('GET', path)
        assert on_board['active'] == 0
        assert req('GET', path+'/items/0') == item
        reboot_rev = on_board['rev']
        samples.append(('On-device decorations', menu))
    finally: stop(sim)

    token = None  # Simulator pairing is in in-memory fake NVS. The wardrobe itself is on disk.
    sim = start(data)
    try:
        pair()
        persisted = req('GET', path)
        assert persisted['active'] == 0 and persisted['rev'] == reboot_rev and req('GET', path+'/items/0') == item
        req('DELETE', path+f'/items/0?ifRev={reboot_rev-1}', expect=409)
        again = screenshot('reboot')
        samples.append(('After simulator reboot', again))
        assert req('DELETE', path+f'/items/0?ifRev={reboot_rev}') == {'rev':reboot_rev+1,'active': None,'items':[]}
        req('GET', path+'/items/0', expect=404)
        req('DELETE','/api/v1/pair')
        req('GET',path,expect=401)
    finally: stop(sim)

out = Image.new('RGB', (670,560),'#262430')
d = ImageDraw.Draw(out)
for i,(title,im) in enumerate(samples):
    x,y = (i%2)*330+10, (i//2)*275+10
    d.text((x,y+5),title,fill='#fff5ff')
    out.paste(im,(x,y+24))
out.save(OUT / 'wardrobe-native-preview.png')
print('Wardrobe LVGL PASS: LAN pairing/upload/read, eye layer, built-in toggle, reboot, delete, revoke, two-client CAS')
