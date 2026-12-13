#!/usr/bin/env python3
"""Resolve the 90 stock decoration fits. Source: authored fit landmarks + Kobi body/sprite tables.

JSON is the shared wire/Android asset. The C table must be reproduced from the same
rounded poses. Coordinates are unscaled body units (R=100, right/down positive).
Do not apply these poses to custom wardrobe images.
"""
import argparse
import json
import math
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SHAPES = ("cercle", "galet", "nuage", "squircle", "capsule", "goutte")
# Each row is deliberately authored for all six body supports, in SHAPES order.
# ["crown", sprite contact (x,y), six (body x, inset from outline, scale, final degrees)].
# ["side", ... six (body y, inward x depth from left contour, scale, degrees)].
# ["band", ... six (relative body height, x bias, width / cross-section, degrees)].
# ["pin", ... six (relative height, fractional left-to-right inset, scale, degrees)].
FIT = {
    "firehat": ("crown", (.50, .86), ((0,10,.86,5),(16,8,.85,1),(-25,8,.77,2),(1,10,.90,5),(0,8,.89,5),(1,13,.78,4))),
    "chili": ("crown", (.56, .91), ((-8,5,.90,8),(13,5,.83,12),(-29,5,.78,2),(-10,5,.88,8),(-12,5,.78,8),(0,8,.79,7))),
    "propeller": ("crown", (.55, .94), ((0,7,.95,0),(18,7,.88,1),(-24,7,.85,-4),(0,7,.98,0),(1,8,.89,0),(0,8,.86,0))),
    "cowboy": ("crown", (.50, .77), ((0,10,.89,5),(12,9,.85,0),(-26,7,.76,1),(1,9,.98,6),(0,8,.88,5),(1,14,.76,5))),
    "duck": ("crown", (.48, .91), ((-3,5,.96,0),(16,5,.88,-2),(-24,5,.86,1),(-4,5,.93,0),(-4,5,.83,0),(0,8,.84,1))),
    "splash": ("crown", (.59, .89), ((-30,6,.94,-10),(-8,6,.88,-9),(-40,5,.80,-12),(-32,6,.93,-9),(-35,6,.78,-9),(-10,8,.78,-10))),
    "pencil": ("side", (.63, .38), ((-62,8,.86,0),(-53,8,.80,-4),(-50,11,.78,-7),(-61,9,.89,2),(-37,8,.79,-7),(-48,10,.75,-12))),
    "cat": ("crown", (.50, .86), ((-24,6,.91,-8),(5,6,.87,-9),(-31,6,.85,-4),(-25,6,.96,-7),(-26,6,.84,-9),(-5,9,.78,-6))),
    "scarf": ("band", (.58, .46), ((.791,-4,1.18,-4),(.777,-4,1.14,-4),(.803,-3,1.15,-5),(.806,-4,1.11,-4),(.795,-4,1.16,-4),(.774,-2,1.16,-5))),
    "santa": ("crown", (.38, .82), ((-14,8,.98,-6),(6,8,.91,-8),(-27,8,.89,-5),(-15,8,1.00,-6),(-14,8,.88,-6),(-2,12,.88,-6))),
    "holly": ("crown", (.51, .74), ((-50,9,.91,-9),(-36,9,.87,-9),(-44,8,.83,-11),(-53,9,.93,-10),(-49,8,.79,-12),(-12,10,.77,-14))),
    "bell_scarf": ("band", (.50, .49), ((.785,-3,1.08,-3),(.781,-4,1.07,-3),(.804,-2,1.06,-3),(.807,-3,1.03,-3),(.811,-2,1.07,-4),(.782,-1,1.08,-4))),
    "witch": ("crown", (.50, .86), ((-12,7,.98,-7),(9,8,.90,-10),(-25,8,.87,-7),(-13,8,1.00,-7),(-14,8,.88,-7),(-2,12,.83,-7))),
    "pumpkin": ("pin", (.49, .48), ((.743,.195,.80,-11),(.748,.195,.75,-12),(.766,.198,.76,-9),(.748,.184,.82,-10),(.797,.194,.68,-10),(.764,.224,.62,-11))),
    "bat": ("crown", (.50, .73), ((-47,8,.89,-12),(-32,8,.85,-11),(-45,8,.79,-12),(-51,8,.92,-12),(-48,7,.78,-12),(-12,10,.74,-13))),
}

def profiles():
    text = (ROOT / 'components/kobi_ui/src/kobi_tables.c').read_text(encoding='utf-8')
    ids = re.findall(r'"([a-z]+)"', re.search(r'KOBI_SHAPE_IDS.*?=\{(.*?)\};', text)[1])
    rows = re.findall(r'\{([\d.,]+)\}', text.split('const float KOBI_SHAPE_RADII')[1].split('const char')[0])
    assert len(rows) == len(ids)
    mapped = {}
    for id_, row in zip(ids, rows):
        radii = [float(v) for v in row.split(',')]
        assert len(radii) == 64
        pts = [(r*100*math.cos(j*math.tau/64), r*100*math.sin(j*math.tau/64)) for j,r in enumerate(radii)]
        mapped[id_] = pts
    return ids, mapped

def cut(pts, at, vertical):
    a,b = (0,1) if vertical else (1,0)
    isects = [p[b] + (q[b]-p[b])*(at-p[a])/(q[a]-p[a]) for p,q in zip(pts, pts[1:]+pts[:1])
              if p[a] != q[a] and min(p[a],q[a]) <= at <= max(p[a],q[a])]
    if not isects:
        raise ValueError(f'attachment line misses outline: {at} vertical={vertical}')
    return min(isects), max(isects)

def resolve(meta, pts, spec, preset):
    kind, (u,v), _ = spec
    x, y, scale, rotation = preset
    if kind == 'crown':
        y += cut(pts, x, True)[0]
    elif kind == 'side':
        x, y = cut(pts, x, False)[0] + y, x
    else:
        top = min(p[1] for p in pts)
        yv = top + (max(p[1] for p in pts) - top)*x
        left,right = cut(pts, yv, False)
        if kind == 'pin':
            x,y = left + (right-left)*y, yv
        else:
            scale = (right-left)*scale/meta['width']
            x,y = (left+right)/2 + y, yv
    dx = (u - meta['anchor'][0]) * scale * meta['width']
    dy = (v - meta['anchor'][1]) * scale * meta['width'] * meta['aspect']
    t = math.radians(rotation)
    return [round(x-dx*math.cos(t)+dy*math.sin(t),3), round(y-dx*math.sin(t)-dy*math.cos(t),3),
            round(scale,4), round(rotation,3)]

def render():
    opts = (ROOT/'components/kobi_ui/assets/deco_gen.c').read_text(encoding='utf-8')
    opts += (ROOT/'components/kobi_ui/assets/deco_seasonal_entries.inc').read_text(encoding='utf-8')
    entries = re.findall(r'\{"([^"]+)", "[^"]+", deco_\w+_map, (\d+), (\d+), ([-.\d]+)f, ([-.\d]+)f, ([-.\d]+)f, [-.\d]+f, [-.\d]+f, [-.\d]+f\}', opts)
    assert len(entries) == len(FIT) == 15 and tuple(FIT) == tuple(row[0] for row in entries)
    ids, bodies = profiles()
    by_selection = [ids.index(id_) for id_ in SHAPES]
    items = []
    for index,(id_,w,h,wu,a,b) in enumerate(entries,1):
        m = {'id':id_, 'selection':index, 'width':float(wu), 'aspect':round(int(h)/int(w),8), 'anchor':[float(a),float(b)]}
        m['poses'] = [resolve(m, bodies[name], FIT[id_], cfg) for name,cfg in zip(SHAPES,FIT[id_][2])]
        items.append(m)
    payload = {'schema':1, 'shapes':list(SHAPES), 'items':items}
    header = ['/* Generated by tools/gen_deco_fit.py; protocol/deco-fit.json is the shared Android asset. */',
              'static const int KOBI_SETTING_SHAPES[6] = {'+', '.join(map(str,by_selection))+'};',
              'static const deco_pose_t KOBI_DECO_FITS[KOBI_DECO_N][6] = {']
    for item in items:
        header += ['    { /* '+item['id']+' */']
        for p in item['poses']:
            header += ['        {'+', '.join(f'{v:.4f}f' for v in p)+'},']
        header += ['    },']
    return {ROOT/'protocol/deco-fit.json':json.dumps(payload,ensure_ascii=False,indent=2)+'\n',
            ROOT/'components/kobi_ui/assets/deco_fit.inc':'\n'.join(header+['};',''])}

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--check',action='store_true',help='Require all committed outputs to be reproducible')
    check = parser.parse_args().check
    for path,data in render().items():
        if check:
            assert path.read_text(encoding='utf-8') == data, f'{path} out of sync'
        else:
            path.write_text(data,encoding='utf-8')

if __name__ == '__main__':
    main()
