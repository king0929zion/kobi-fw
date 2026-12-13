#!/usr/bin/env python3
"""Touch the native LVGL 2048 page and verify every move against an independent oracle."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build-sim' / '2048-shots'
SIM = Path(os.environ.get('KOBI_SIM_BIN', str(ROOT / 'build-sim/kobi_sim')))
OUT.mkdir(parents=True, exist_ok=True)

def swipe(x0, y0, x1, y1):
    return f'press {x0} {y0}\nmove {(x0+x1)//2} {(y0+y1)//2}\nmove {x1} {y1}\nrelease\nwait 150\n'

DIRS = {
    'left':  (150, 100, 45, 100),
    'right': (45, 100, 194, 100),
    'up':    (103, 192, 103, 64),
    'down':  (103, 72, 103, 227),
}
moves = 'lurdlurdldurdlur'
intro = 'theme light\ngo apps\nwait 800\n' + swipe(287, 105, 32, 105)
intro += 'wait 650\nshot app-center\npress 43 155\nrelease\nwait 800\ngame2048state\n'
noise = 'press 104 101\nmove 107 102\nrelease\ngame2048state\n'
noise += 'press 104 101\nmove 47 101\ntouchlost\nrelease\ngame2048state\n'
play = ''.join(swipe(*DIRS[next(k for k in DIRS if k.startswith(ch))]) + 'game2048state\n' for ch in moves)
exit_and_reopen = (
    'shot light\npress 20 20\nrelease\nwait 800\ngame2048state\n'
    'press 43 155\nrelease\nwait 800\ngame2048state\n'
    'theme dark\nwait 500\ngame2048state\nshot dark\n'
    'press 258 210\nrelease\nwait 450\nshot restart-confirm\n'
    'press 5 5\nrelease\nwait 500\ngame2048state\n'
    'press 258 210\nrelease\nwait 500\npress 224 145\nrelease\nwait 500\ngame2048state\n'
    'shot restarted\npress 20 20\nrelease\nwait 800\ngame2048reboot\n'
    'press 43 155\nrelease\nwait 800\ngame2048state\n'
)

def run(commands, data):
    script = Path(data) / 'script.txt'
    script.write_text(commands)
    p = subprocess.run([SIM, script, OUT], cwd=ROOT,
                       capture_output=True, text=True, timeout=90, env=dict(os.environ, KOBI_SIM_DATA=data))
    print(p.stdout, end='')
    assert p.returncode == 0, p.stderr
    rows = []
    for ln in p.stdout.splitlines():
        if ln.startswith('GAME2048 '):
            fields = dict(re.findall(r'(\w+)=([\d,]+)', ln))
            rows.append((int(fields['live']), int(fields['score']), int(fields['best']),
                         tuple(map(int, fields['cells'].split(',')))))
    return rows

def verify_move(a, b, direction):
    expected = list(a[3])
    gained = 0
    for lane in range(4):
        line = [4*lane+i if direction in 'lr' else 4*i+lane for i in range(4)]
        if direction in 'rd':
            line.reverse()
        v = [expected[i] for i in line if expected[i]]
        reduced = []
        while v:
            n = v.pop(0)
            if v and v[0] == n:
                v.pop(0)
                n += 1
                gained += 2**n
            reduced.append(n)
        for i, exp in zip(line, reduced+[0]*(4-len(reduced))):
            expected[i] = exp
    if tuple(expected) == a[3]:
        assert a == b
    else:
        assert b[0] == 1 and b[1] == a[1]+gained and b[2] == b[1]
        spawned = [i for i in range(16) if expected[i] != b[3][i]]
        assert len(spawned) == 1, (direction, a, b, expected)
        n, = spawned
        assert expected[n] == 0 and b[3][n] in (1, 2)

with tempfile.TemporaryDirectory(prefix='kobi-2048-') as data:
    records = run(intro + noise + play + exit_and_reopen, data)
    first, tap, interrupted = records[:3]
    assert first[0] == 1 and first[1:3] == (0, 0) and sum(bool(x) for x in first[3]) == 2
    assert tap == interrupted == first, (tap, interrupted, first)
    prior = first
    updates = records[3:3+len(moves)]
    for direction, later in zip(moves, updates, strict=True):
        verify_move(prior, later, direction)
        prior = later
    assert prior[1] > 0, prior
    closed, reopened, dark, cancelled, restarted, loaded = records[3+len(moves):]
    assert closed[0] == 0 and closed[1:] == prior[1:]
    assert reopened == dark == cancelled == prior, records
    assert restarted[0] == 1 and restarted[1:3] == (0, prior[2]), restarted
    assert sum(bool(x) for x in restarted[3]) == 2
    assert loaded[0] == 1 and loaded[1:3] == (0, prior[2]), (loaded, prior)
print('2048 LVGL PASS (App Center, swipe oracle, cancel, restart, theme, saved record)')
