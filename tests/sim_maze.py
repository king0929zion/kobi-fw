#!/usr/bin/env python3
"""Exercise the real LVGL page with simulated accelerometer readings."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / 'build-sim' / 'maze-shots'
OUTPUT.mkdir(parents=True, exist_ok=True)
script = """go apps
wait 800
press 287 105
move 240 105
move 170 105
move 80 105
move 32 105
release
wait 700
shot app-page
press 279 76
release
wait 800
mark
mazestate
shot calibration
mazeimu 0 0 1
press 160 151
release
wait 730
mazestate
mazeimu 0 0.44 0.898
press 160 151
release
wait 730
mazestate
mazeimu -0.52 0 0.854
press 160 151
release
wait 730
mazestate
mazeimu 0 0 1
wait 225
mazeimu 0 0.58 0.815
wait 168
mazestate
shot rolling
wait 364
mazestate
shot wall-impact
wait 668
mazestate
mazeimu off
wait 410
mazestate
mazeimu 0 0 1
wait 400
shot light-level-1
press 270 19
release
wait 510
mazestate
shot level-selector-1
press 73 85
release
wait 350
mazestate
press 270 19
release
wait 280
press 157 140
release
wait 450
mazestate
shot light-level-5
theme dark
wait 510
mazestate
shot dark-level-5
press 270 19
release
wait 280
press 245 193
release
wait 280
mazestate
shot level-selector-2
press 160 141
release
wait 280
mazestate
press 244 85
release
wait 350
mazestate
shot dark-level-9
press 270 19
release
wait 280
mazestate
shot level-selector-2-selected
press 6 6
release
wait 280
mazestate
press 270 19
release
wait 280
press 74 194
release
wait 280
mazestate
press 157 85
release
wait 350
mazestate
shot dark-level-2
press 22 20
release
wait 700
mazestate
mark
"""
with tempfile.TemporaryDirectory(prefix='kobi-maze-') as data:
    commands = Path(data) / 'script.txt'
    commands.write_text(script)
    result = subprocess.run([os.environ.get('KOBI_MAZE_SIM', ROOT/'build-sim'/'kobi_sim'), commands, OUTPUT],
                            cwd=ROOT, capture_output=True, text=True, timeout=90,
                            env=dict(os.environ, KOBI_SIM_DATA=data))
print(result.stdout, end='')
assert result.returncode == 0, result.stderr

rows = []
for ln in result.stdout.splitlines():
    if ln.startswith('MAZE '):
        rows.append(dict(re.findall(r'(\w+)=(-?[\d.]+)', ln)))
assert len(rows)==20, rows
(initial, pose1, pose2, calibrated, rolling, impact, against, loss, menu, first, middle, themed,
 second_page, blank, last, last_marker, dismissed, first_again, level2, closed) = rows
assert initial['live']=='1' and initial['mode']=='0'
assert pose1['stage']=='1' and pose2['stage']=='2'
assert calibrated['mode']=='1' and calibrated['stream']=='1'
assert float(rolling['x']) > 1.7 and float(rolling['vx']) > 2.5
assert rolling['paint'] == '1' and rolling['paintX'] != calibrated['paintX'], rolling
assert float(impact['impact']) > 4.0 and float(impact['vx']) < 0 and impact['flash']=='1', impact
assert 3.6 < float(against['x']) < 3.74 and abs(float(against['y'])-1.5)<.03
assert float(against['vx']) == 0.0 and against['flash']=='0'
assert loss['x']==against['x'] and loss['y']==against['y']
assert menu['stream']=='0' and menu['selectorPage']=='1'
assert first['level']=='0' and first['selectorPage']=='0' and float(first['x'])==1.5, first
assert middle['level']=='4' and middle['selectorPage']=='0', middle
assert themed['mode']=='1' and themed['level']=='4', themed
assert second_page['selectorPage']=='2' and blank['selectorPage']=='2' and blank['level']=='4', blank
assert last['level']=='8' and last['selectorPage']=='0', last
assert last_marker['selectorPage']=='2' and last_marker['stream']=='0', last_marker
assert dismissed['selectorPage']=='0' and dismissed['level']=='8', dismissed
assert first_again['selectorPage']=='1' and first_again['level']=='8', first_again
assert level2['level']=='1' and level2['mode']=='1', level2
assert closed['live']=='0' and closed['stream']=='0'
assert re.search(r'MARK .*top=apps', result.stdout)
print('MAZE LVGL PASS')
