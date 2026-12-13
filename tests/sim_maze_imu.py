#!/usr/bin/env python3
"""Native LVGL maze distinguishes motion, transient failure, and a missing IMU."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
out = root / 'build-sim/maze-imu-shots'
out.mkdir(parents=True, exist_ok=True)
actions = '''
go maze
wait 800
mazestate
mazeimu off
wait 350
mazestate
mazeimu 0 0 1.55
press 160 151
release
wait 220
mazestate
shot moving-not-missing
mazeimu missing
wait 420
mazestate
shot missing
press 160 151
release
wait 400
mazestate
mazeimu 0 0 1
wait 180
mazestate
press 160 151
release
mazeimu frozen
wait 690
mazestate
wait 1200
mazestate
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
wait 180
mazeimu off
wait 320
mazestate
wait 780
mazestate
shot retrying
mazeimu 0 0 1
wait 300
mazestate
mazeimu 0 0.58 0.815
wait 270
mazestate
mazeimu safe
wait 410
mazestate
shot safe
mazeimu busy
wait 420
mazestate
shot busy
home
wait 750
mazestate
'''
with tempfile.TemporaryDirectory(prefix='kobi-maze-imu-') as tmp:
    script = Path(tmp) / 'script'
    script.write_text(actions)
    sim = os.environ.get('KOBI_MAZE_SIM', root / 'build-sim/kobi_sim')
    r = subprocess.run([sim, script, out], cwd=root, capture_output=True,
                       text=True, timeout=90, env=dict(os.environ, KOBI_SIM_DATA=tmp))
    assert r.returncode == 0, r.stderr
    print(r.stdout, end='')
rows = [dict(re.findall(r'(\w+)=(-?[\d.]+)', x)) for x in r.stdout.splitlines() if x.startswith('MAZE ')]
assert len(rows) == 18, rows
(start, transient, moving, absent, absent_retry, restored_cal, frozen, frozen_timeout,
 step_one, step_two, calibrated, short_play, long_play, restored_play, rolling, safe, busy, left) = rows
assert start['mode'] == '0' and start['imu'] == '1' and start['warning'] == '0'
assert transient['imu'] == '2' and transient['warning'] == '0'
assert moving['imu'] == '1' and moving['sample'] == '0' and moving['warning'] == '0' and moving['stage'] == '0'
assert absent['warning'] == '1' and absent['warningState'] == '3'
assert absent_retry['warning'] == '1' and absent_retry['warningState'] == '3'
assert restored_cal['warning'] == '0' and restored_cal['imu'] == '1'
assert frozen['sample'] == '1' and frozen['n'] == '1'
assert frozen_timeout['sample'] == '0' and frozen_timeout['stage'] == '0' and frozen_timeout['warning'] == '0'
assert step_one['stage'] == '1' and step_two['stage'] == '2' and calibrated['mode'] == '1'
assert short_play['warning'] == '0' and float(short_play['vx']) == 0.
assert long_play['warning'] == '1' and long_play['warningState'] == '2'
assert restored_play['warning'] == '0' and float(restored_play['vx']) == 0.
assert float(rolling['x']) > float(restored_play['x'])
assert safe['warningState'] == '4' and busy['warningState'] == '5'
assert left['live'] == '0' and left['stream'] == '0'
print('Maze IMU LVGL PASS: missing, transient, freeze, real motion, automatic resume, safe mode, worker unavailable')
