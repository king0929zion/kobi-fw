"""One touch may cross several targets. Only the final displacement commits."""
import tempfile, os, subprocess
from pathlib import Path
with tempfile.TemporaryDirectory() as d:
    for points, target in [
        ([(226,118),(160,58)], 'control'),
        ([(224,118),(160,57),(100,118)], 'ai'),
        ([(95,118),(220,118)], 'apps'),
        ([(225,118),(160,118)], 'desktop'),
        ([(207,118)], 'desktop')]:
        script=Path(d)/'gesture.txt'
        script.write_text('shootmode 1\nboot\nwait 4000\nhome\nwait 600\npress 160 118\nwait 35\n'+
            ''.join(f'move {x} {y}\nwait 45\n' for x,y in points)+'release\nwait 900\ndevstate\n')
        out=subprocess.check_output(['build-sim/kobi_sim',str(script),d],env=dict(os.environ,KOBI_SIM_DATA=d+'/data'),text=True)
        dev=[l for l in out.splitlines() if l.startswith('DEV ')][-1]
        print(points, dev[:82])
        assert 'top='+target in dev,dev
