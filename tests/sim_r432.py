"""Protocol 1.3 and LVGL regression checks. Run from firmware root."""
import tempfile,subprocess,os,sys,re,json,time
from pathlib import Path
sim=str(Path('build-sim/kobi_sim').resolve())
with tempfile.TemporaryDirectory() as d:
    env=dict(os.environ,KOBI_SIM_DATA=d+'/data')
    script=Path(d)/'drag.txt'
    script.write_text("""shootmode 1
boot
wait 4000
home
wait 500
press 160 118
move 180 118
wait 30
deskstate
dragbench
move 270 118
wait 30
deskstate
touchlost
release
wait 800
deskstate
devstate
""")
    out=subprocess.check_output([os.environ.get('BENCH_SIM',sim),str(script),d],env=env,text=True)
    print('\n'.join(l for l in out.splitlines() if l.startswith(('DESK ','DRAG ','DEV '))))
    if 'BENCH_SIM' in os.environ: sys.exit()
    a,b,c=[json.loads(x) for x in re.findall(r'DESK (\{.*?\})',out)]
    assert abs(a['oxT']-20)<1 and 60<b['oxT']<72 and c['oxT']==0 and not c['down']
    assert 'renders=0 ' in out and 'top=desktop' in out
    port='19638'
    p=subprocess.Popen([sim,'--http',port,d],env=env,stdout=subprocess.DEVNULL)
    try:
        sys.argv=[sys.argv[0],'http://127.0.0.1:'+port,d]
        helpers=Path('tests/sim_api_effects.py').read_text().split("rq('POST', '/api/v1/settings/reset'")[0]
        helpers=helpers.replace("h = {'Content-Type'", "h = {'X-Kobi-Proto':'1.3','Content-Type'")
        import socket
        for _ in range(100):
            try:
                with socket.create_connection(('127.0.0.1',int(port)),.2): break
            except OSError: time.sleep(.1)
        exec(helpers)
        assert not FAIL
        def get(part):
            status,value=rq('GET','/api/v1/'+part)
            assert status==200,(part,status)
            return value
        cfg=get('config')
        base=cfg['settings']
        assert base==get('settings')['settings'] and cfg['providers']==get('providers')
        fields={g+'.'+k for g,v in base.items() for k in v}
        expected={g+'.'+k for g,k in re.findall(r'\{"(\w+)", "(\w+)", FT_',Path('components/kobi_core/src/kapi.c').read_text())}
        assert fields==expected and len(fields)==89,(fields^expected,len(fields))
        print('config/settings/providers一致',len(base),'组',len(fields),'字段')
        caps=get('capabilities')['enums']
        for group,values in base.items():
            changes={}
            for key,v in values.items():
                name=group+'.'+key
                choices=caps.get(name,[])
                if name=='ai.provider': continue
                if type(v)==bool: v=not v
                elif choices: v=next((x for x in choices if x!=v),v)
                elif name=='weather.city': v=dict(name='长沙',lat=28.2,lon=112.9)
                elif name=='notify.forwardApps': v={k:not val for k,val in v.items()}
                elif name.endswith(('From','To')): v='12:15'
                else: v={'display.brightness':37,'display.volume':23,'display.wallLift':32,'voice.ttsSpeed':42,'env.offset':-2.3,'device.name':'Kobi2','kobi.callUser':'Zion','ai.persona':'Test','kobi.deco':3,'kobi.shape':2,'power.nightLevel':4,'ai.memoryTopK':3}.get(name,v)
                changes[key]=v
            status,res=patch(group,changes)
            assert status==200,(group,status,res)
            cur=get('config')['settings'][group]
            assert cur==get('settings')['settings'][group]
            for k,v in changes.items():
                assert cur[k]==v or (k=='city' and cur[k]['name']==v['name'] and abs(cur[k]['lat']-v['lat'])<1e-4 and abs(cur[k]['lon']-v['lon'])<1e-4),(group,k,v,cur[k])
            print(group,len(changes),'written',sum(v!=values[k] for k,v in changes.items()),'changed')
        patch('clock',{'tz':'Asia/Tokyo'})
        assert rq('GET','/__sim/nvs',auth=False)[1]['tz']==540
        original=base['display']['brightness']
        rq('GET','/__sim/bright?v='+str(original),auth=False)
        assert rq('GET','/__sim/nvs',auth=False)[1]['brightness']==original
        assert get('config')['settings']['display']['brightness']==original
        print('NVS timezone and device brightness return OK')
    finally:
        p.terminate(); p.wait()
