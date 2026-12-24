"""Compare 30 s of unattended desktop against r4.3.15's 833 calls / 6335229 pixels."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

with tempfile.TemporaryDirectory() as d:
    path = Path(d)
    script = path/'idle.txt'
    script.write_text('shootmode 1\nboot\nwait 4000\nhome\nwait 1200\n'
                      'motion start\nwait 30000\nmotion idle\ncheckfb\ndevstate\n')
    result = subprocess.check_output(['build-sim/kobi_sim', script, path], text=True,
                                     env=dict(os.environ, KOBI_SIM_DATA=str(path/'data')), timeout=90)
    sample = re.search(r'MOTION idle frames=(\d+) px=(\d+) calls=(\d+)', result)
    assert sample and 'FB mismatch=0' in result and 'top=desktop' in result, result
    print(sample[0])
    frames, pixels, calls = map(int, sample.groups())
    assert 550 <= frames <= 800 and 0 < pixels < 6335229 and frames <= calls <= 833
