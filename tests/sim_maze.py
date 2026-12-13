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
wait 1200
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
shot level-selector
press 244 101
release
wait 510
mazestate
shot light-level-2
theme dark
wait 510
mazestate
shot dark-level-2
press 270 19
release
wait 510
press 244 137
release
wait 510
mazestate
shot dark-level-3
press 22 20
release
wait 700
mazestate
mark
"""
with tempfile.TemporaryDirectory(prefix='kobi-maze-') as data:
    commands = Path(data) / 'script.txt'
    commands.write_text(script)
    result = subprocess.run([ROOT/'build-sim'/'kobi_sim', commands, OUTPUT],
                            cwd=ROOT, capture_output=True, text=True, timeout=90,
                            env=dict(os.environ, KOBI_SIM_DATA=data))
print(result.stdout, end='')
assert result.returncode == 0, result.stderr

rows = []
for ln in result.stdout.splitlines():
    if ln.startswith('MAZE '):
        rows.append(dict(re.findall(r'(\w+)=([\d.]+)', ln)))
assert len(rows)==11, rows
initial, pose1, pose2, calibrated, against, loss, menu, level2, themed, level3, closed = rows
assert initial['live']=='1' and initial['mode']=='0'
assert pose1['stage']=='1' and pose2['stage']=='2'
assert calibrated['mode']=='1' and calibrated['stream']=='1'
assert 3.6 < float(against['x']) < 3.74 and abs(float(against['y'])-1.5)<.03
assert loss['x']==against['x'] and loss['y']==against['y']
assert menu['stream']=='0'
assert level2['level']=='1' and level3['level']=='2'
assert themed['mode']=='1' and themed['level']=='1', themed
assert closed['live']=='0' and closed['stream']=='0'
assert re.search(r'MARK .*top=apps', result.stdout)
print('MAZE LVGL PASS')
