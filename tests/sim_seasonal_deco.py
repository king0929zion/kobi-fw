#!/usr/bin/env python3
"""LVGL touch/paint regression and same-firmware seasonal previews. Requires Pillow."""
from pathlib import Path
from PIL import Image, ImageDraw
import json
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SIM = Path(os.environ.get('KOBI_SIM_BIN', str(ROOT / 'build-sim/kobi_sim')))
OUT = ROOT / 'build-sim' / 'seasonal-shots'
OUT.mkdir(parents=True, exist_ok=True)

def tap(x, y, ms=400):
    return f'press {x} {y}\nrelease\nwait {ms}\n'

def set_kobi(**fields):
    return 'r43set ' + json.dumps({'kobi': fields}, separators=(',', ':')) + '\n'

cmd = 'theme light\ngo appearance\nwait 850\nshot appearance\n'
cmd += tap(286, 20, 850) + 'mark\nshot daily\n'
cmd += tap(198, 20) + 'shot christmas-empty\n'
expected = []
for tab, first in ((198, 10), (244, 13)):
    for offset, (x,y) in enumerate(((266, 82), (175, 168), (266, 168))):
        idx = first + offset
        cmd += tap(tab, 20) + tap(x, y, 850)
        cmd += f'kapiget /api/v1/settings\nshot select-{idx}\n'
        expected.append(idx)
        cmd += 'home\nwait 850\n' + f'shot light-{idx}\n'
        cmd += 'theme dark\nwait 500\n' + f'shot dark-{idx}\n'
        cmd += 'theme light\ngo deco\nwait 700\n'
# Picking None on the Halloween shelf; original scarf remains reachable.
cmd += tap(175, 82) + 'kapiget /api/v1/settings\n' + tap(154, 20)
cmd += tap(158, 207) + 'kapiget /api/v1/settings\nshot daily-restored\n'
expected += [0, 9]
cmd += 'home\nwait 750\n'
for shape in range(6):
    for deco in range(10, 16):
        cmd += set_kobi(shape=shape, deco=deco)
        cmd += f'wait 525\nshot shape-{shape}-{deco}\n'
cmd += set_kobi(shape=0, deco=10, expression='sleepy') + 'wait 850\nshot sleepy-santa\n'
cmd += set_kobi(shape=5, deco=15, expression='happy') + 'wait 850\nshot happy-bat\n'
cmd += 'go ai\nwait 900\nshot ai-bat\n'

with tempfile.TemporaryDirectory(prefix='kobi-seasonal-test-') as td:
    script = Path(td) / 'script.txt'
    script.write_text(cmd)
    proc = subprocess.run([SIM, script, OUT], cwd=ROOT, env=dict(os.environ, KOBI_SIM_DATA=td),
                          text=True, capture_output=True, timeout=150)
    assert proc.returncode == 0, proc.stderr
    assert any(line.startswith('MARK ') and 'top=deco' in line for line in proc.stdout.splitlines())
    assert all(line == 'R43SET 200' for line in proc.stdout.splitlines() if line.startswith('R43SET ')), proc.stdout
    choices = [json.loads(line[9:])['settings']['kobi']['deco'] for line in proc.stdout.splitlines()
               if line.startswith('KAPI 200 ')]
    assert choices == expected, (choices, expected)

def panel(items, columns, fname, crop=None):
    w, h = (320, 240) if crop is None else (crop[2] - crop[0], crop[3] - crop[1])
    rows, gap, cap = (len(items) + columns - 1)//columns, 10, 23
    result = Image.new('RGB', (columns*(w+gap)+gap, rows*(h+gap+cap)+gap), '#25252e')
    writer = ImageDraw.Draw(result)
    for idx, (name, label) in enumerate(items):
        x, y = gap + idx % columns * (w+gap), gap + idx // columns * (h+gap+cap)
        with Image.open(OUT / f'{name}.ppm') as s:
            pix = s.copy() if crop is None else s.crop(crop)
        result.paste(pix, (x, y+cap))
        writer.text((x,y+4), label, fill='#f2edf8')
    result.save(OUT / f'{fname}.png')

names = ['Santa hat', 'Holly clip', 'Bell scarf', 'Witch hat', 'Pumpkin pin', 'Bat clip']
panel([('appearance','Appearance > Decorations'), ('daily', 'Daily collection')]
      + [(f'select-{i}', names[i-10]) for i in range(10,16)], 3, 'seasonal-picker')
panel([(f'{theme}-{i}', f'{names[i-10]} | {theme}') for theme in ('light','dark') for i in range(10,16)],
      3, 'seasonal-desktop')
panel([(f'shape-{shape}-{deco}', names[deco-10]) for shape in range(6) for deco in range(10,16)],
      6, 'seasonal-body-shapes', (90, 39, 230, 187))
panel([('sleepy-santa','Sleepy'),('happy-bat','Happy'),('ai-bat','AI page')], 3, 'seasonal-expression')
print('SEASONAL LVGL PASS: 6 touches, None, daily restore, 12 themes, 36 shape fits, 3 expressions/pages')
