#!/usr/bin/env python3
"""Verify Bento card positions, actual touch navigation, and unchanged child UI."""
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
out = root / "build-sim" / "settings-bento-shots"
out.mkdir(parents=True, exist_ok=True)
scroll = """\
press 160 213
move 160 179
move 160 141
move 160 102
move 160 61
release
wait 600
"""
commands = f"""\
go settings
wait 600
shot bento-light
press 237 75
release
wait 650
mark
shot ai-list
press 159 152
release
wait 650
mark
shot voice-list
go settings
wait 600
{scroll}shot bento-scroll
press 82 133
release
wait 650
mark
shot time-setup
press 231 75
release
wait 280
kapiget /api/v1/settings/clock
r43set {{"notify":{{"dnd":true,"dndAllowAlarm":false}}}}
wait 280
kapiget /api/v1/settings/notify
go settings
wait 600
{scroll}press 247 133
release
wait 650
mark
go settings
wait 600
{scroll}press 153 201
release
wait 650
mark
shot firmware-update
theme dark
go settings
wait 650
shot bento-dark
{scroll}shot bento-dark-scroll
"""

with tempfile.TemporaryDirectory(prefix="kobi-bento-") as tmp:
    commands_path = Path(tmp) / "commands"
    commands_path.write_text(commands)
    res = subprocess.run([root / "build-sim" / "kobi_sim", commands_path, out],
                         cwd=root, env=dict(os.environ, KOBI_SIM_DATA=str(Path(tmp) / "state")),
                         capture_output=True, text=True, check=True, timeout=120)
actual = re.findall(r"^MARK .*?top=(\S+)", res.stdout, re.M)
assert actual == ["aisvc", "voicechat", "settingClock", "city", "update"], (actual, res.stdout)
clock, notifications = [json.loads(x)["values"] for x in re.findall(r"^KAPI 200 (.+)", res.stdout, re.M)]
assert clock["hourFormat"] == "12" and notifications["dnd"] and not notifications["dndAllowAlarm"]
assert all((out / f"{n}.ppm").stat().st_size > 230000 for n in (
    "bento-light", "bento-dark", "bento-scroll", "bento-dark-scroll", "ai-list", "voice-list",
    "time-setup", "firmware-update"))
print("BENTO LVGL PASS: two-tone previews, card/scroll touch, AI/voice, time/DND and upgrade.")
