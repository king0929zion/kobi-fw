#!/usr/bin/env python3
"""All 90 stock poses in the actual LVGL renderer; checks eye cores/support/room."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument('--sim', type=Path, default=ROOT/'build-sim/kobi_sim')
parser.add_argument('--out', type=Path, default=ROOT/'build-sim/deco-fit-shots')
a = parser.parse_args()
out = a.out.resolve(); out.mkdir(parents=True, exist_ok=True)

subprocess.run(['python3', str(ROOT/'tools/gen_deco_fit.py'), '--check'], cwd=ROOT, check=True)
manifest = json.loads((ROOT/'protocol/deco-fit.json').read_text(encoding='utf-8'))
assert manifest['schema'] == 1 and len(manifest['shapes']) == 6 and len(manifest['items']) == 15
for i, item in enumerate(manifest['items'],1):
    assert item['selection'] == i and len({tuple(p) for p in item['poses']}) == 6
    assert all(p[2] > 0 for p in item['poses'])

# All 90 light and dark. The control has no built-in or custom asset.
script = ''.join(f'theme {theme}\n' +
                 ''.join(f'decofit {shape} {i}\nshot {theme}-{shape}-{i}\n'
                         for shape in range(6) for i in range(16))
                 for theme in ['light','dark'])
with tempfile.TemporaryDirectory(prefix='kobi-deco-fit-') as td:
    p = Path(td)/'script.txt'; p.write_text(script, encoding='utf-8')
    proc = subprocess.run([a.sim.resolve(), p, out], cwd=ROOT, env={**os.environ,'KOBI_SIM_DATA':td},
                          capture_output=True, text=True, timeout=180)
    assert proc.returncode == 0, proc.stderr + proc.stdout[-1000:]

shape_labels = ['Bloub','Pebble','Cloud','Soft Square','Capsule','Drop']
labels = ['Fire helmet','Chili','Bamboo rotor','Cowboy hat','Duck','Splash','Pencil','Cat','Scarf',
          'Santa hat','Holly clip','Bell scarf','Witch hat','Pumpkin pin','Bat clip']
try:
    font = ImageFont.truetype("DejaVuSans.ttf", 13)
    title = ImageFont.truetype("DejaVuSans.ttf", 19)
except OSError:
    font = title = ImageFont.load_default()

def load(theme, s, i):
    return Image.open(out/f'{theme}-{s}-{i}.ppm').convert('RGB')

def render_panels(theme):
    crop = (61,4,250,198)
    dim = (crop[2]-crop[0],crop[3]-crop[1])
    for start, end, family in [(1,6,'Daily A'),(6,10,'Daily B'),(10,16,'Seasonal')]:
        w,h = dim
        x0, y0, sep = 126,74,7
        img = Image.new('RGB',(x0+6*(w+sep)+4,y0+(end-start)*(h+sep)+9), '#292933' if theme=='dark' else '#F9FAFC')
        ink = '#ECECF4' if theme=='dark' else '#27283B'
        draw=ImageDraw.Draw(img)
        draw.text((14,13),f'KOBI  /  {family}  /  {theme.title()}  /  LVGL firmware render',fill=ink,font=title)
        for s,name in enumerate(shape_labels):
            draw.text((x0+s*(w+sep)+8,50), name, fill=ink, font=font)
        for i in range(start,end):
            y = y0+(i-start)*(h+sep)
            draw.text((14,y+89),f'{i:02d} {labels[i-1]}',fill=ink,font=font)
            for s in range(6):
                img.paste(load(theme,s,i).crop(crop),(x0+s*(w+sep),y))
        img.save(out/f'{theme}-{family.lower().replace(" ","-")}.png')

errors = []
data = []
for theme, body, eye in [('light',(23,32,58),(249,249,249)),('dark',(255,255,255),(23,21,28))]:
    bases=[]
    for s in range(6):
        ref = np.asarray(load(theme,s,0),dtype='int16')
        mask = (np.abs(ref-body).max(axis=2) <= 8)
        eyes = (np.abs(ref-eye).max(axis=2) <= 5)
        assert mask.sum() > 3500 and eyes.sum() > 250, (theme,s,mask.sum(),eyes.sum())
        bases.append(mask)
        for item in manifest['items']:
            i = item['selection']
            now = np.asarray(load(theme,s,i),dtype='int16')
            diff = (np.abs(ref-now).sum(axis=2) >= 15)
            # Render pipeline draws eyes last: every solid eye pixel must remain identical.
            n_lost = ((np.abs(ref-now).max(axis=2) > 2) & eyes).sum()
            # Decorations, including loose visual shapes such as water/splash, need real anchor overlap.
            contact = (mask & diff).sum()
            yy,xx = np.nonzero(diff)
            margin = min(xx.min(), yy.min(), 319-xx.max(), 239-yy.max()) if len(xx) else 0
            metrics = (theme, manifest['shapes'][s], item['id'], int(diff.sum()), int(contact), int(n_lost), int(margin))
            data.append(metrics)
            if n_lost or contact < 12 or margin < 5:
                errors.append(metrics)
    assert len({b.tobytes() for b in bases}) == 6, 'the six selected body contours must actually differ'
    render_panels(theme)
labels = ('theme','shape','decoration','decorated_pixels','contact_pixels','eye_core_pixels_changed','viewport_margin')
(out/'validation.tsv').write_text('\t'.join(labels)+'\n'+'\n'.join('\t'.join(map(str,r)) for r in data)+'\n',encoding='utf-8')
assert not errors, errors
print(f'{len(data)} stock renders checked (90 pairs × 2 themes): silhouette support, eye cores and screen margins.')
