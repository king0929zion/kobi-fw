#!/usr/bin/env python3
"""Real LVGL bubble fitting/dismissal. Usage: tests/sim_bubble_geometry.py SIM SHOT_DIR."""
import os, re, shutil, subprocess, sys, tempfile
from pathlib import Path
sim, shots = map(lambda p: Path(p).resolve(), sys.argv[1:3])
shots.mkdir(parents=True, exist_ok=True)
BOOT = "shootmode 1\ntime 14:36\nboot\nwait 4000\nhome\nwait 7500\n"

def run(name, message, after="", dark=False):
    with tempfile.TemporaryDirectory() as td:
        d = Path(td)
        (d/"script").write_text(BOOT+("theme dark\nwait 400\n" if dark else "")+
             f"bubble {message}\nwait 600\nbubgeom\nshot {name}\n"+after)
        e = dict(os.environ, KOBI_SIM_DATA=str(d/"data"))
        if "KOBI_RES" not in e:
            e["KOBI_RES"] = str(sim.parent/"kobi-res.bin")
        out = subprocess.check_output([str(sim), str(d/"script"), str(d)], env=e, text=True)
        for p in d.glob("*.ppm"):
            shutil.copy2(p, shots/p.name)
        geoms = [tuple(map(int, g)) for g in re.findall(r"^BUBGEOM w=(\d+) h=(\d+) x=(\d+) y=(\d+) more=(\d+)", out, re.M)]
        assert geoms, out
        for w,h,x,y,_ in geoms:
            assert 40 <= w <= 172 and x+w==314 and y==26 and y+h <= 220, geoms
        return geoms, out

short, _ = run("bubble-short", "喝水")
medium, _ = run("bubble-medium", "记得下午开会")
long, expanded_out = run("bubble-full", "会议纪要已经准备好记得先看今天新增的内容然后把要讨论的问题写进笔记等下开会开始前再核对时间和地点不要忘了拿上水杯",
    "press 284 48\nrelease\nwait 300\nbubgeom\nshot bubble-open\ngo apps\nwait 950\nbubgeom\n",True)
assert short[0][0] < medium[0][0] < long[0][0], (short,medium,long)
assert short[0][1] == medium[0][1] < long[0][1], (short,medium,long)
assert len(long)==2 and long[0][-1] and long[1][0] > long[0][0] and long[1][1] > long[0][1] and not long[1][-1], long
assert "BUBGEOM hidden" in expanded_out, expanded_out
_, swipe = run("bubble-swipe", "喝水", "press 293 41\nmove 266 41\nmove 243 41\nmove 221 41\nrelease\nwait 600\nbubgeom\n")
assert "BUBGEOM hidden" in swipe
print("PASS short, medium, folded/expanded 60-character Chinese, right-edge/touch/swipe bounds")
