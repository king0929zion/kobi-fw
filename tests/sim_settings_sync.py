#!/usr/bin/env python3
"""Exercise Settings controls in the real LVGL simulator, then assert protocol readback."""
import json
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build-sim" / "settings-alignment"
OUT.mkdir(parents=True, exist_ok=True)
commands = """\
go settings
wait 500
shot 01-settings
go aisvc
wait 500
shot 02-ai
go voicechat
wait 500
shot 03-voice
r43set {"voice":{"continuous":false}}
wait 300
shot 04-voice-remote
go tts
wait 500
shot 05-tts
press 233 84
release
wait 110
shot 06-tide-draft
kapiget /api/v1/providers
press 292 18
release
wait 650
mark
kapiget /api/v1/providers
wait 2100
shot 07-voice-tide
go aiAdv
wait 500
shot 08-ai-advanced
press 157 75
release
wait 300
kapiget /api/v1/settings/device
go settingClock
wait 500
shot 09-time
press 230 75
release
wait 350
kapiget /api/v1/settings/clock
theme dark
wait 500
go voicechat
wait 500
shot 10-dark-voice
press 172 209
move 172 104
move 172 75
release
wait 450
shot 11-voice-controls
"""
with tempfile.TemporaryDirectory(prefix="kobi-settings-sim-") as tmp:
    script = Path(tmp) / "commands.txt"
    script.write_text(commands)
    result = subprocess.run(
        [ROOT / "build-sim" / "kobi_sim", script, OUT], cwd=ROOT,
        env=dict(os.environ, KOBI_SIM_DATA=str(Path(tmp) / "state")), capture_output=True, text=True, check=True, timeout=120
    )
    assert all((OUT / f"{n}.ppm").stat().st_size > 230000 for n in (
        "01-settings", "02-ai", "03-voice", "04-voice-remote", "05-tts",
        "06-tide-draft", "07-voice-tide", "08-ai-advanced", "09-time", "10-dark-voice", "11-voice-controls"))
    assert (OUT / "03-voice.ppm").read_bytes() != (OUT / "04-voice-remote.ppm").read_bytes()
    assert "R43SET 200" in result.stdout
    assert "top=voicechat" in result.stdout
    data = [json.loads(line.removeprefix("KAPI 200 ")) for line in result.stdout.splitlines() if line.startswith("KAPI 200 ")]
    assert len(data) == 4, result.stdout
    def voice(o): return next(row["voice"] for row in o["tts"]["items"] if row["id"] == "deepseek")
    observed = [voice(data[0]), voice(data[1]), data[2]["values"]["replyLang"], data[3]["values"]["hourFormat"]]
    assert observed == ["stella", "tide", "en", "12"], observed
    print("LVGL Settings: live remote toggle, draft unreleased, Tide saved, reply language and clock controls verified.")
