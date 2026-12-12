"""Exercise the actual LVGL 12480-pixel partial buffer. Compare updates with full redraws at the same virtual tick."""
import tempfile,os,sys,subprocess,re
from pathlib import Path
sim=sys.argv[1] if len(sys.argv)>1 else 'build-sim/kobi_sim'
with tempfile.TemporaryDirectory() as d:
 def run(lines):
    p=Path(d)/'commands'
    p.write_text('shootmode 1\nboot\nwait 4000\nhome\nwait 600\n'+'\n'.join(lines)+'\n')
    return subprocess.check_output([sim,str(p),d],text=True,env=dict(os.environ,KOBI_SIM_DATA=d+'/data'),timeout=120)
 moves=[(x,118+(i%7-3)*9) for i,x in enumerate([180,211,260,90,26,112,224,160,105,219]*5)]
 checks=[]
 for theme in ['light','dark']:
    checks+=['theme '+theme,'wait 400','press 160 118']
    for x,y in moves: checks+=[f'move {x} {y}','checkfb']
    checks+=['touchlost','release']+['wait 32','checkfb']*12
 output=run(checks)
 errors=list(map(int,re.findall('FB mismatch=(\\d+)',output)))
 print('partial vs full',len(errors),'frames, mismatched',sum(x>0 for x in errors),'max pixels',max(errors))
 lines=['motion init','press 160 118']+[f'move {x} {y}' for x,y in moves]+['motion drag','touchlost','release','wait 600']
 for name in ['ai','apps','control','settings']:
    lines+=['home','wait 600','motion reset','go '+name,'wait 380','motion '+name,'wait 500','devstate','motion reset','back','wait 380','motion back-'+name,'wait 500']
 lines+=['home','wait 500','motion reset','press 299 180']+[f'move {299-x} 180' for x in range(5,155,5)]+['motion swipe-ai','release','wait 600','devstate']
 result=run(lines)
 print('\n'.join(l for l in result.splitlines() if l.startswith(('MOTION','DEV ')) and 'reset' not in l))
 assert len(errors)==124 and not any(errors)
