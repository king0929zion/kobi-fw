#!/usr/bin/env python3
"""Press the actual firmware keyboard through the LVGL pointer simulator."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
SIM = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else ROOT / "build-sim/kobi_sim"


def check(name, script, expected):
    with tempfile.TemporaryDirectory(prefix="kobi-keyboard-") as directory:
        work = Path(directory)
        commands = work / "commands.txt"
        commands.write_text(script, encoding="utf-8")
        result = subprocess.run([SIM, commands, work], cwd=ROOT, text=True,
                                encoding="utf-8", capture_output=True, check=True,
                                env=dict(os.environ, KOBI_SIM_DATA=str(work / "data")),
                                timeout=45)
        states = [line[3:] for line in result.stdout.splitlines() if line.startswith("KB ")]
        assert len(states) == len(expected), (name, states, expected)
        for index, (state, pattern) in enumerate(zip(states, expected), 1):
            assert re.fullmatch(pattern, state), (name, index, state, pattern)
        print(f"{name}: {len(states)} passed")


def val(text="", py="", candidates=0, repeat=0):
    return (rf"val=<{re.escape(text)}> py=<{re.escape(py)}> "
            rf"candidates={candidates} repeat={repeat}")


check("tap, pending pinyin and resuming", """\
go keyboard
wait 800
press 295 175
kbstate
release
wait 700
kbstate
kbtype ni
kbstate
press 295 175
release
wait 600
kbstate
press 295 175
release
wait 600
kbstate
press 16 90
release
kbstate
press 14 18
release
wait 650
kbstate
""", [val("hell", repeat=1), val("hell"), val("hell", "ni", "[1-9][0-9]*"),
      val("hell", "n", "[1-9][0-9]*"), val("hell"),
      val("hell", "q", "[1-9][0-9]*"), "closed"])

check("candidate selection, UTF-8 and empty", """\
kbtest utf8
wait 800
press 295 175
release
wait 650
kbstate
press 295 175
release
wait 650
kbstate
kbtype hao
press 20 54
release
kbstate
press 295 175
release
kbstate
press 295 175
wait 650
kbstate
release
press 295 175
wait 650
kbstate
release
press 16 90
release
kbstate
press 300 20
release
wait 700
kbstate
""", [val("你好"), val("你"), val("你毫米"), val("你毫"), val(), val(),
      val("", "q", "[1-9][0-9]*"), "closed"])

check("held, released and reset password/key", """\
go kbpw
wait 800
press 295 162
release
wait 550
kbstate
press 295 162
wait 512
kbstate
release
wait 600
kbstate
kbtest key
wait 650
press 295 162
touchlost
wait 650
kbstate
release
press 14 18
release
wait 650
kbstate
""", [val("•••••"), val("••", repeat=1), val("••"), val("•••••"), "closed"])

check("URL/numeric layout and rapid replacement", """\
kbtest url
wait 700
press 24 218
release
press 295 175
release
wait 650
kbstate
press 295 175
kbtest forceclose
go keyboard
wait 700
release
kbstate
press 16 90
kbtest forceclose
go keyboard
wait 700
release
kbstate
""", [val("https://x."), val("hello"), val("hello")])
