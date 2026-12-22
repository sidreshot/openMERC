#!/usr/bin/python3
"""Compare common_gaze sight logs with gaze on in both, motion only in second.
For --side use common_run_clock extended through t24.5 (late third runner).
"""
import argparse
from collections import defaultdict
from pathlib import Path
import re
from statistics import mean

ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument('--side', action='store_true')
ap.add_argument('baseline', type=Path)
ap.add_argument('test', type=Path)
args = ap.parse_args()
old, new = (p.read_text(errors='replace') for p in (args.baseline, args.test))
for log in (old, new):
    assert 'ShutdownGame' in log and not re.search(r'ERROR:|SnapPosition|too many pending', log)
for event in ('STATE', 'HEARD', 'POS', 'WIND', 'HIT', 'STRIDE'):
    a, b = (re.findall('^CI_' + event + ' .*', log, re.M) for log in (old, new))
    assert a and a == b, event + ' missing or changed'

spread = defaultdict(list)
for gait, side, x, down in re.findall(r'CI_ARM gait (\d+) side (\d+) phase \S+ lateral (\S+) drop (\S+)', new):
    assert abs(float(x)) < .42 and float(down) > .4
    spread[gait, side].append(abs(float(x)))
assert len(spread) >= (6 if args.side else 4)
for arm, poses in sorted(spread.items()):
    assert max(poses) - min(poses) > .045, f'{arm} constant elbow spread: {min(poses)}..{max(poses)}'
    print(arm, 'elbow', min(poses), max(poses))

assert 'CI_DRIVE ' not in old
tracks = defaultdict(list)
for handle, x, y, z in re.findall(r'CI_DRIVE handle (\d+) shift (\S+) (\S+) (\S+)', new):
    x, y, z = map(float, (x, y, z))
    assert abs(x) < 3 and -5 < y < 0 and -3 < z <= 0
    tracks[handle].append(x)
assert len(tracks) >= (3 if args.side else 2)
if args.side:
    # Three-runner doorway fixture: the group must not list to one side.
    leans = [mean(xs) for xs in tracks.values()]
    assert min(leans) < 0 < max(leans), leans
for handle, offsets in tracks.items():
    assert max(offsets) - min(offsets) > .4, handle
    print('body', handle, 'lateral', min(offsets), max(offsets))
errors = [float(err) for yaw, pitch, err in re.findall(r'CI_GAZE .* aim (\S+) (\S+) before \S+ after (\S+)', new)
          if abs(float(yaw)) < 60 and abs(float(pitch)) < 25]
assert errors and max(errors) < .1
cost = [mean(map(float, re.findall(r'CI_FERAL .* us (\S+)', log))) for log in (old, new)]
print('in-range gaze', len(errors), 'max error', max(errors), 'sprint us/pass', *map(round, cost))
assert cost[1] < cost[0] + 35
