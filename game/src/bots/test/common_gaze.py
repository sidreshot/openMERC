#!/usr/bin/python3
"""Compare a pair of common_wander --sight runs, head_snap 1, debug 6.
Render t34–38 with om_fxview '8 -456 54 4 -39 0 0'. Enable
om_survival_common_gaze on the second server only.
"""
import argparse
import math
from pathlib import Path
import re
from statistics import mean

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('control', type=Path)
parser.add_argument('test', type=Path)
args = parser.parse_args()
old, new = (path.read_text(errors='replace') for path in (args.control, args.test))
for log in old, new:
    assert 'ShutdownGame' in log and not re.search('ERROR:|SnapPosition|too many pending', log)
    assert 'CI_LOOK ' in log and 'CI_HIT ' in log
assert 'CI_GAZE ' not in old
rows = re.findall(r'CI_GAZE ent (\d+) target (\d+) clip (\w+) aim (\S+) (\S+) before (\S+) after (\S+)', new)
assert rows, 'no target-relative gaze on rendered models'
assert {r[1] for r in rows} == {'1'} and len({r[0] for r in rows}) >= 2
for event in ('STATE', 'HEARD', 'HOLD', 'POS', 'WIND', 'HIT'):
    a, b = (re.findall('^CI_' + event + ' .*', s, re.M) for s in (old, new))
    assert a and a == b, event + ' changed'
for phase, pattern in [('run', r'_R(AIM)?_'), ('melee', r'MSLASH|TKNIFE')]:
    samples = [tuple(map(float, r[3:])) for r in rows if re.search(pattern, r[2])]
    assert samples and all(math.isfinite(v) for row in samples for v in row), phase
    aligned = [(before, after) for yaw, pitch, before, after in samples
               if abs(yaw) < 60 and abs(pitch) < 25 and before > 5]
    assert aligned and mean(b for a, b in aligned) < mean(a for a, b in aligned), phase
    print(phase, len(samples), 'within reach', len(aligned), 'mean degrees',
          round(mean(a for a, b in aligned), 2), '->', round(mean(b for a, b in aligned), 2))
costs = [float(s) for s in re.findall(r'CI_NECK .* us (\S+)', new)]
assert mean(costs) < 100
print('draw passes', len(costs), 'mean us', round(mean(costs), 2))
