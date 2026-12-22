"""Repeatedly interrupt real LVGL page transitions and exercise skin picker reuse."""
import os
import re
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
sim = root / "build-sim/kobi_sim"
commands = ["boot", "wait 3500", "home"]
for i in range(12):
    target = ("apps", "control", "ai")[i % 3]
    commands += [f"go {target}", "wait 40", "home", "wait 480", "mark",
                 "go appearance", "wait 600", "wxmem"]
    for x, y in [(178, 68), (268, 68), (178, 135), (268, 135), (178, 199), (268, 199)]:
        commands += [f"press {x} {y}", "wait 42", "release", "wait 62"]
    commands += ["wait 540", "mark", "checkfb", "wxmem", "go deco", "wait 65",
                 "home", "wait 550", "checkfb", "mark"]
with tempfile.TemporaryDirectory() as td:
    work = Path(td)
    script = work / "stress.txt"
    script.write_text("\n".join(commands)+"\n")
    out = subprocess.check_output([sim, script, work], cwd=root, text=True, timeout=120,
                                  env=dict(os.environ, KOBI_SIM_DATA=str(work/"data")))
    marks = re.findall(r"MARK .*?top=(\w+)", out)
    assert marks == ["desktop", "appearance", "desktop"] * 12, marks
    mismatch = [int(x) for x in re.findall(r"FB mismatch=(\d+)", out)]
    assert len(mismatch) == 24 and max(mismatch) == 0, mismatch
    objects = list(map(int, re.findall(r"WXM top=appearance objects=(\d+)", out)))
    assert len(objects) == 24 and len(set(objects)) == 1, objects
    print("12 navigation cycles, 72 picker taps, 24 framebuffer comparisons passed")
