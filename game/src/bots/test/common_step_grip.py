#!/usr/bin/python3
"""Compare step_grip off/on in the common_run_clock.py northbound scene.

Render through t24.4 for the late runner. One actor per gait. Use paired
logs per preset. Compare the heel with and without actual shoe displacement
on the same draw, not different render schedules. This measures longitudinal
slip near the floor, not toe contact or foot locking on uneven terrain.
"""
import argparse
from math import isfinite
from pathlib import Path
import re
from statistics import mean, median

from common_run_clock import check


def contacts(text, gait):
    poses = {}
    for m in re.finditer(rf'^CI_CONTACT gait {gait} t (\S+) y (\S+) left (\S+) (\S+) right (\S+) (\S+)'
                         r'(?:\nCI_STEPFIT dy (\S+) (\S+) vertices (\d+) (\d+))?', text, re.M):
        t, y, l, lh, r, rh, dl, dr, nl, nr = map(float, m.groups('0'))
        if not all(map(isfinite, (t, y, l, lh, r, rh, dl, dr))):
            raise ValueError('non-finite contact')
        if m[7] and (not nl or not nr or max(abs(dl), abs(dr)) > 3.002):
            raise ValueError('missing shoe or excessive shift')
        poses[t] = y, ((l, lh, dl), (r, rh, dr))
    return poses


def measure(control, test, gait):
    if any(d for _, feet in contacts(control, gait).values() for _, _, d in feet):
        raise ValueError('grip active in control')
    poses = contacts(test, gait)
    raw, fitted = [[], []], [[], []]
    for start, end in zip(poses, list(poses)[1:]):
        y, a = poses[start]
        z, b = poses[end]
        dt = end - start
        if -210 < y < z < 250 and 0.003 <= dt <= 0.105 and 180 < (z-y)/dt < 285:
            for i, ((p, h, u), (q, k, v)) in enumerate(zip(a, b)):
                if 0 < min(h, k) and max(h, k) < 8:
                    raw[i].append(abs(q-p)/dt)
                    fitted[i].append(abs(q+v-p-u)/dt)
    print('gait', gait, 'pairs L/R', *map(len, raw))
    if min(map(len, raw)) < 3:
        raise ValueError('insufficient contact pairs; repeat with denser sampling')
    for stat in (mean, median):
        before, after = (stat(l + r) for l, r in (raw, fitted))
        print(stat.__name__, round(before, 2), '->', round(after, 2))
        if after >= 0.85 * before:
            raise ValueError('less than 15% drift reduction')
    if any(mean(b) > mean(a) for a, b in zip(raw, fitted)):
        raise ValueError('one foot regressed')
    times = [median(map(float, re.findall(rf'^CI_FERAL gait {gait} .* us (\S+)', s, re.M)))
             for s in (control, test)]
    print('median pose us', *times)
    if not all(map(isfinite, times)) or times[1] - times[0] > 35:
        raise ValueError('pose budget exceeded')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', nargs=2, type=Path)
    paths = parser.parse_args().logs
    if not all(check(p) for p in paths):
        raise ValueError('invalid clock or incomplete chase')
    logs = [p.read_text(errors='replace') for p in paths]
    for key in ('HEARD', 'FRAME', 'POS', 'WIND', 'HIT'):
        a, b = (re.findall('^CI_' + key + ' .*', s, re.M) for s in logs)
        if not a or a != b:
            raise ValueError(key + ' missing or changed')
        print(key, len(a))
    for gait in (2, 3):
        measure(*logs, gait)
