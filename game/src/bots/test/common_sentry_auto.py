#!/usr/bin/env python3
"""Patrol yard, om_sentry_auto 1 + om_sentry_debug 2. Leave 3 s after last shot."""
import re
import sys
from collections import Counter
from pathlib import Path

log = Path(sys.argv[1]).read_text(errors='replace')
assert 'ShutdownGame' in log and 'ERROR:' not in log
shots = re.findall(r'SENTRY shot tick (\d+) ent (\d+) target (\d+) ammo (\d+)', log)
assert shots
poses = {}
for tick, gun, yaw, pitch, target, lined, ready in re.findall(
        r'SENTRY aim (\d+) gun (\d+) yaw ([-.\d]+) pitch ([-.\d]+) range \d+ target (\d+) lined (\d) ready (\d+)', log):
    prev = poses.get((gun, int(tick)-1))
    if prev:
        assert abs(float(yaw)-prev[0]) <= 12.01 and abs(float(pitch)-prev[1]) <= 6.01
    poses[gun, int(tick)] = float(yaw), float(pitch), target, lined, int(ready)
longest = 0
handoffs = 0
for gun in {s[1] for s in shots}:
    prev, count, ammo = -1, 0, None
    for tick, ent, target, left in shots:
        if gun != ent:
            continue
        tick = int(tick)
        _, _, aimed, lined, ready = poses[gun, tick]
        assert tick > prev and tick >= ready and lined == '1' and aimed == target
        if prev >= 0 and tick - prev <= 8 and poses[gun, prev][2] != target:
            # Even a nearby replacement requires a fresh, non-instant lock.
            assert ready >= prev + 3
            handoffs += 1
        assert ammo is None or int(left) == ammo-1
        ammo = int(left)
        count = count+1 if tick == prev+1 else 1
        longest = max(count, longest)
        prev = tick
assert 5 <= longest <= 8, longest
assert len({s[2] for s in shots}) > 1
if '--empty' in sys.argv:
    assert len({s[1] for s in shots}) == 1 and ammo == 0 and len(shots) == 50
    assert handoffs
    if 'OMsnd:' in log and 'start sentry/' in log:
        assert log.count('start sentry/mk2_empty.wav') == 1
if '--brass' in sys.argv:
    brass = re.findall(r'BRASS eject gun (\d+) ammo (\d+)', log)
    assert Counter(brass) == Counter((s[1], s[3]) for s in shots), (len(brass), len(shots))
    assert 'BRASS bounce' in log and log.count('BRASS retire') == len(brass)
    assert re.findall(r'BRASS retire active (\d+)', log)[-1] == '0'
    samples = re.findall(r'BRASS age ([.\d]+) pos [-.\d ]+ scale ([.\d]+) rest (\d)', log)
    assert any(float(age) < .2 and float(scale) == 1 for age, scale, _ in samples)
    assert any(float(age) > 1.8 and 0 < float(scale) < 1 and rest == '1'
               for age, scale, rest in samples)
    # The first case can graze the side of the curb at x=128 above the yard.
    if '--yard' in sys.argv:
        rests = re.findall(r'BRASS age [\d.]+ pos [-.\d]+ [-.\d]+ ([-.\d]+) scale [\d.]+ rest 1', log)
        assert rests and max(map(float, rests)) < 1, rests[:1]
else:
    assert 'BRASS eject' not in log
print('shots', len(shots), 'guns', Counter(s[1] for s in shots), 'longest', longest, 'handoffs', handoffs,
      'targets', len({s[2] for s in shots}), 'last ammo', shots[-1][-1], 'bounces', log.count('BRASS bounce'))
