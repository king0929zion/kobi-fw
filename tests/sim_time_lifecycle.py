#!/usr/bin/env python3
"""Exercise real Kobi timer, Pomodoro and calendar UI services across simulated boots."""
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SIM = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else ROOT / "build-sim/kobi_sim"


def epoch(hour, minute):
    return int(datetime(2026, 12, 13, hour, minute, tzinfo=timezone.utc).timestamp())


def run(folder, script, source=1, now=epoch(11, 0), **fixtures):
    data = folder / "data"
    data.mkdir(exist_ok=True)
    commands = folder / "commands.txt"
    commands.write_text(script, encoding="utf-8")
    env = {**os.environ, "KOBI_SIM_DATA": str(data), "KOBI_SIM_LIFE_CLOCK": f"{source} {now}"}
    for key, value in fixtures.items():
        env[f"KOBI_SIM_LIFE_{key.upper()}"] = str(value)
    result = subprocess.run([SIM, commands, folder], cwd=ROOT, env=env,
                            capture_output=True, text=True, check=True, timeout=45)
    return [json.loads(line[5:]) for line in result.stdout.splitlines() if line.startswith("LIFE ")]


with tempfile.TemporaryDirectory(prefix="kobi-life-") as temp:
    folder = Path(temp)
    now = epoch(11, 0)
    timer = f"1 120 {now - 30} 120 0 0"
    pomo = f"1 1500 {now - 30} 50 0 3"
    a, b = run(folder, "lifeprobe\nwait 800\nlifeprobe\n", tmr=timer, pomo=pomo)
    assert a["timer"] == {"state": "idle", "durationSec": 120, "leftSec": 120}, a
    assert a["pomo"]["phase"] == "long_break" and a["pomo"]["roundsDone"] == 4, a
    assert a["inbox"] == b["inbox"] == 2 and a["sounds"] == b["sounds"] == 2, (a, b)
    c, = run(folder, "wait 800\nlifeprobe\n", tmr=b["timerSnapshot"], pomo=b["pomoSnapshot"])
    assert c["inbox"] == c["sounds"] == 0 and c["pomo"]["roundsDone"] == 4, c
    print("trusted overdue: consume once across two independent boots")

    a, b = run(folder, f"lifeprobe\nlifeclock 1 {now}\nwait 800\nlifeprobe\n",
               source=0, tmr=timer, pomo=pomo)
    assert a["timer"]["state"] == b["timer"]["state"] == "paused", (a, b)
    assert a["timer"]["leftSec"] == b["timer"]["leftSec"] == 120, (a, b)
    assert a["pomo"]["state"] == b["pomo"]["state"] == "paused", (a, b)
    assert a["pomo"]["roundsDone"] == b["pomo"]["roundsDone"] == 3 and b["sounds"] == 0, (a, b)
    timer, pomo = b["timerSnapshot"], b["pomoSnapshot"]
    a, b, c = run(folder, """\
go timer
wait 800
press 240 105
release
wait 1300
lifeprobe
press 240 105
release
wait 1400
lifeprobe
go pomo
wait 800
press 211 181
release
wait 1500
lifeprobe
""", tmr=timer, pomo=pomo)
    assert a["timer"]["state"] == "running" and a["timer"]["leftSec"] < 120, a
    assert b["timer"]["state"] == "paused" and b["timer"]["leftSec"] == a["timer"]["leftSec"], (a, b)
    assert c["pomo"]["state"] == "running" and c["pomo"]["leftSec"] < 50, c
    print("invalid RTC: restore paused, then resume/pause from real UI")

    timer = f"1 120 {now + 20} 120 0 0"
    a, b = run(folder, f"lifeprobe\nlifeclock 3 {now + 8 * 3600}\nwait 1100\nlifeprobe\n", tmr=timer)
    assert a["timer"]["leftSec"] == 20 and b["timer"]["leftSec"] == 19 and b["sounds"] == 0, (a, b)
    assert int(b["timerSnapshot"].split()[2]) == now + 8 * 3600 + 20, b
    print("wall clock re-sync: running duration uses monotonic ticks, persisted deadline rebases")

    timer = f"1 120 {now + 1} 120 0 0"
    pomo = f"1 1500 {now + 1} 50 0 3"
    a, b = run(folder, """\
lifescreen 1
lifenoflash 1
wait 1600
lifeprobe
lifenoflash 0
wait 500
lifeprobe
""", tmr=timer, pomo=pomo, dnd=0)
    assert a["timer"]["state"] == a["pomo"]["state"] == "running" and a["inbox"] == a["sounds"] == 0, a
    assert b["timer"]["state"] == b["pomo"]["state"] == "idle", b
    assert b["off"] and not b["banner"] and b["inbox"] == 2 and b["sounds"] == 0, b
    c, = run(folder, "lifescreen 1\nwait 1700\nlifeprobe\n", tmr=timer, pomo=pomo, dnd=1)
    assert not c["off"] and c["banner"] and c["inbox"] == c["sounds"] == 2, c
    print("timers while screen off: no alert before commit; DND only inbox unless alarm override")

    data = folder / "data"
    event = {"id": 17, "date": "2026-12-14", "time": "00:05", "title": "Midnight",
             "remind": 10, "repeat": 0, "fired": 0}
    path = data / "events.json"
    path.write_text(json.dumps([event]), encoding="utf-8")
    pre = epoch(23, 55)
    a, b, c, d = run(folder, f"""\
lifescreen 1
lifecalendar
lifeprobe
lifeclock 1 {pre}
failwrite events.json
lifecalendar
lifeprobe
failwrite off
lifecalendar
lifeprobe
lifecalendar
lifeprobe
""", source=0, now=pre, dnd=0)
    assert a["inbox"] == b["inbox"] == 0, (a, b)
    assert c["inbox"] == d["inbox"] == 1 and d["off"] and not d["banner"] and d["sounds"] == 0, (c, d)
    assert json.loads(path.read_text())[0]["fired"] == (pre + 600) // 60, path.read_text()
    e, = run(folder, "lifecalendar\nlifeprobe\n", now=pre + 660)
    assert e["inbox"] == e["sounds"] == 0, e
    print("calendar: untrusted clock, write failure, midnight lead, quiet delivery, reboot deduplication")
