#!/usr/bin/python3
"""Check server HUD transitions on the common_waves.py preview fixture.

Use om_survival_wave_hud 1 and om_botdebug 4. For --ready and --leave set
wave_pause 60 and move to 128 1892 156 before clearing. For --leave move
back to 0 2176 152 three seconds into preparation. --queue uses the blocked
near-player fixture from common_hidden.py, with all three still pending.
"""
import argparse
import re
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('log', type=Path)
for name in ('ready', 'leave', 'queue'):
    parser.add_argument('--' + name, action='store_true')
args = parser.parse_args()
log = args.log.read_text(errors='replace')
assert 'ShutdownGame' in log and 'SnapPosition' not in log
rows = [(float(t), int(w), int(n), int(sec), int(ready)) for t, w, n, sec, ready in
        re.findall(r'CI_WAVE_HUD t (\S+) (\d+) (\d+) (\d+) (\d+)', log)]
assert rows and rows[0][1:] == (1, 3, 0, 0), rows
if args.queue:
    assert 'living 0 wave 1 spawned 0' in log and 'living 3 wave 1 spawned 3' in log
    assert len(rows) == 1, rows
elif args.leave:
    assert rows[1][1:] == (1, 0, 10, 1) and rows[-1][4] == 0 and 50 < rows[-1][3] < 60, rows
else:
    duration = 10 if args.ready else 3
    expected = [(1, 0, sec, int(args.ready)) for sec in range(duration, 0, -1)]
    expected.append((2, 6, 0, 0))
    assert [i[1:] for i in rows[1:len(expected)+1]] == expected, rows
    assert abs(rows[len(expected)][0] - rows[1][0] - duration) < .11, rows
print(args.log.parent.name, rows)
