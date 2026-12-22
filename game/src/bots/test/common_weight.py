#!/usr/bin/python3
"""Compare weight off/on in the common_run_clock.py scene through t24.4.
Both clients need motion and gaze. For --sync use 10 Hz and identical
camera schedules to compare every rendered foot, arm and server stride.
For the 300 ms loop at 10 Hz use --sweep with three off/on pairs at
sprint phases 0.28, 0.34 and 0.40. Only pool extrema, never timelines.
"""
import argparse
import math
from pathlib import Path
import re
from statistics import median

from common_arm_cycle import profile, sweep
from common_run_clock import check


def straight(log, gait):
    pattern = (r'^CI_DRIVE handle \d+ shift (\S+) (\S+) (\S+)\n'
               rf'CI_FERAL gait {gait} .* us (\S+)\n(?:CI_ARM .*\n){{2}}'
               rf'CI_CONTACT gait {gait} t (\S+) y (\S+) left \S+ (\S+) right \S+ (\S+)')
    poses, costs = [], []
    for m in re.finditer(pattern, log, re.M):
        x, y, z, us, t, origin, left, right = map(float, m.groups())
        if not all(map(math.isfinite, (x, y, z, us, t, origin, left, right))):
            raise ValueError('non-finite pose')
        if not (abs(x) < 3 and -5 < y < 0 and -3 < z <= 0):
            raise ValueError('excessive shift')
        costs.append(us)
        if -210 < origin < 250:
            poses.append((t, left, right, x, y, z))
    if len({p[0] for p in poses}) < 10:
        raise ValueError('sparse straight run')
    return poses, median(costs)


def verify(paths, sync):
    if len(paths) == 6:
        sync = True
        for group in (paths[::2], paths[1::2]):
            sweep(group)
    elif not all(check(p) for p in paths):
        raise ValueError('invalid run clock')
    logs = [p.read_text(errors='replace') for p in paths]
    keys = ['STATE', 'HEARD', 'POS', 'WIND', 'HIT']
    if sync:
        keys.extend(['STRIDE', 'ARM', 'CONTACT', 'STEPFIT'])
    for i in range(0, len(logs), 2):
        pair = logs[i:i+2]
        if len(paths) == 6:
            phase = (0.28, 0.34, 0.40)[i // 2]
            for log in pair:
                values = re.findall(r'^"om_survival_common_sprint_phase" is "([^"]+)"', log, re.M)
                if not values or any(float(v) != phase for v in values):
                    raise ValueError(f'expected sprint phase {phase}')
            if profile(pair[0]) != profile(pair[1]):
                raise ValueError('renderer, preset or scene changed')
        for key in keys:
            a, b = (re.findall('^CI_' + key + ' .*', s, re.M) for s in pair)
            if not a or a != b:
                raise ValueError(key + ' changed or missing')
            print(key, len(a))
        errors = [float(e) for yaw, pitch, e in re.findall(r'CI_GAZE .* aim (\S+) (\S+) before \S+ after (\S+)', pair[1])
                  if abs(float(yaw)) < 60 and abs(float(pitch)) < 25]
        if not errors or not all(0 <= e < 0.1 for e in errors):
            raise ValueError('missing or inaccurate gaze')
        print('gaze samples, peak error', len(errors), max(errors))
    for gait in (1, 2, 3):
        groups = [[], []]
        for i in range(0, len(logs), 2):
            old, before = straight(logs[i], gait)
            new, after = straight(logs[i+1], gait)
            print('gait', gait, 'median us', round(before, 2), round(after, 2))
            if after > before + 35:
                raise ValueError('pose over budget')
            if sync:
                for a, b in zip(old, new, strict=True):
                    if a[:3] != b[:3] or b[4] > a[4] or b[5] > a[5]:
                        raise ValueError('mismatched contact or backward transfer')
                    if a[5] - b[5] > 0.25 and (b[4] >= a[4] or (b[3] - a[3]) * (b[2] - b[1]) <= 0):
                        raise ValueError('expected forward drive over supporting foot')
            groups[0].extend(old)
            groups[1].extend(new)
        for enabled, poses in enumerate(groups):
            high = max(p[5] for p in poses)
            drops = [high - min(z for _, l, r, _, _, z in poses if (l < r) == side)
                     for side in (True, False)]
            print('gait', gait, 'on' if enabled else 'off', 'drop L/R', *map(lambda d: round(d, 3), drops))
            if not enabled and max(drops) > 0.002:
                raise ValueError('control already has vertical drive')
            if enabled and (min(drops) < 0.25 or max(drops) < 0.65):
                raise ValueError('missing transfer on landing')



if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sync', action='store_true')
    parser.add_argument('--sweep', action='store_true')
    parser.add_argument('logs', nargs='+', type=Path)
    args = parser.parse_args()
    if len(args.logs) != (6 if args.sweep else 2):
        parser.error('expected one off/on pair or three with --sweep')
    verify(args.logs, args.sync)
