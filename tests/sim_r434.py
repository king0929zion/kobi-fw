"""Weather panel, cache fallback and retained allocations. Run from fw/."""
import os, re, subprocess, sys, tempfile
from pathlib import Path

sim = sys.argv[1] if len(sys.argv)>1 else 'build-sim/kobi_sim'
setup = 'shootmode 1\nwait 500\ngo apps\nwait 500\n'
enter = 'press 120 70\nrelease\nwait 700\n'
drag = 'press 160 145\nmove 160 120\nmove 160 90\nmove 160 60\n'
up = 'release\nwait 400\n'
close = 'press 122 90\nmove 122 145\nmove 122 188\nrelease\nwait 400\n'
leave = 'back\nwait 700\n'
sample = 'wxmem\n'

def run(script, offline=False):
    f = tmp/'wx.txt'
    f.write_text(setup + script)
    env = dict(os.environ, KOBI_SIM_DATA=str(data), MALLOC_ARENA_MAX='1',
               GLIBC_TUNABLES='glibc.malloc.tcache_count=0')
    env.pop('KOBI_WX_OFFLINE', None)
    if offline: env['KOBI_WX_OFFLINE']='1'
    log = subprocess.check_output([sim, str(f), str(tmp)], env=env, text=True, timeout=90)
    rows = re.findall(r'WXM top=(\w+) objects=(\d+) heap=(\d+) rootChildren=(\d+) lastY=(-?\d+)',log)
    return [(p,int(o),int(h),int(c),int(y)) for p,o,h,c,y in rows]

def check(rows, n, page):
    assert len(rows)==n and all(r[0]==page for r in rows), rows[:3]
    warm = rows[5:]
    heaps = [r[2] for r in warm]
    print('%d %s samples, objects %s, host heap range after warmup %d..%d B' %
          (n,page,sorted({r[1] for r in warm}),min(heaps),max(heaps)))
    assert len({r[1] for r in warm})==1
    assert max(heaps)-min(heaps)<=8192

with tempfile.TemporaryDirectory() as d:
    tmp=Path(d)
    data=tmp/'data'
    data.mkdir()
    rows=run(enter+sample+'shot online\n'+drag+sample+up+sample+close+sample+
             (drag+up+close+'wxrefresh\nwait 200\n'+sample)*40+leave+
             (enter+drag+up+close+leave+sample)*30)
    assert [r[4] for r in rows[1:4]]==[155,50,240],rows[:4]
    assert rows[0][3]==2 and all(r[3]==2 for r in rows[4:44])
    check(rows[4:44],40,'weather')
    check(rows[44:],30,'apps')
    interrupted=run(enter+drag+'touchlost\nrelease\nwait 500\n'+sample+'wxrefresh\nwait 400\n'+sample)
    assert interrupted[0][4]==240 and interrupted[1][3]==2, interrupted
    cache=data/'wx_cache.json'
    raw=cache.read_bytes()
    print('Cache',len(raw),'B')
    assert len(raw)<1024
    ref=(tmp/'online.ppm').read_bytes()
    def offline():
        run(enter+'shot retry\n',True)
        return (tmp/'retry.ppm').read_bytes()
    assert offline()==ref, 'offline rendering differs'
    cache.write_bytes(raw[:20])
    assert offline()!=ref
    cache.write_bytes(raw[:78]+bytes([raw[78]^1])+raw[79:])
    assert offline()!=ref
    run(enter)
    assert offline()==ref
    print('PASS panel drag, refresh, re-entry, offline, truncated cache, CRC, recovery')
