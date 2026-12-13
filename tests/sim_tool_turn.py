#!/usr/bin/env python3
"""Typed Kobi tool loop: actual LVGL route + scripted local model, no network."""
import pathlib
import re
import subprocess
import sys
import tempfile
import os

base = pathlib.Path(__file__).resolve().parents[1]
sim = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else base / "build-sim/kobi_sim").resolve()
cases = (
    ("normal", 40, 2, "亮度已调整。"),
    ("limit", 42, 4, "工具调用上限"),
    ("repeat", 42, 4, "已完成 1 项工具操作"),
    ("await", 100, 1, "确认前不会执行"),
    ("failure", 100, 1, "有工具操作未完成"),
    ("disconnect", 40, 2, "已经提交的工具不会自动重试"),
)
for key, brightness, rounds, expected in cases:
    with tempfile.TemporaryDirectory(prefix="kobi-tool-turn-") as d:
        p = pathlib.Path(d)
        script = p / "test.txt"
        script.write_text(f"boot\nwait 5500\nvoicecfg\ngo ai\nwait 800\naiask tooltest:{key}\nwait 400\naidump\ndevstate\n", encoding="utf-8")
        run = subprocess.run([sim, script, p / "shots"], cwd=base, env={**os.environ, "KOBI_SIM_DATA": str(p / "data")}, capture_output=True, text=True, timeout=35, check=True)
        out = run.stdout
        measured = re.search(r"DEV bright=(\d+) theme=\d+ llmRounds=(\d+)", out)
        assert measured and measured.groups() == (str(brightness), str(rounds)), out[-1500:]
        assert re.search(r"^AIDUMP n=2", out, re.M) and expected in out, out[-1500:]
        assert not ("已完成" in out and key in {"await", "failure"}), out[-1500:]
        print(f"{key}: passed")
