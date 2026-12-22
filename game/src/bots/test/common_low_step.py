#!/usr/bin/env python3
"""Compare low_step 0/1 on the nycctf1 northbound run (feral 1, om_botdebug 6).

One runner of each gait. Use the same pace, camera and frame timing in both
runs. Compare raw heel and mesh-adjusted heel within each pose so render
scheduling cannot bias the result. The server event streams must match.
"""
import argparse
from math import isfinite
from pathlib import Path
import re
from statistics import mean, median

from common_feral import check_arms


def check(control, test):
    if 'CI_STEPFIT ' in control or any('ShutdownGame' not in s for s in (control, test)):
        raise ValueError('invalid control or incomplete run')
    for text in (control, test):
        times = list(map(float, re.findall(r'^CI_CONTACT gait 1 t (\S+)', text, re.M)))
        if not times or any(b < a for a, b in zip(times, times[1:])):
            raise ValueError('missing or non-monotonic low run clock')
    for key in ('HEARD', 'FRAME', 'POS', 'STRIDE', 'HEIGHT', 'WIND', 'HIT'):
        a, b = (re.findall('^CI_' + key + ' .*', s, re.M) for s in (control, test))
        if not a or a != b:
            raise ValueError(key + ' missing or changed')
        print(key, len(a))
    poses = {}
    peak = 0
    for m in re.finditer(r'^CI_CONTACT gait 1 t (\S+) y (\S+) left (\S+) (\S+) right (\S+) (\S+)'
                         r'(?:\nCI_STEPFIT dy (\S+) (\S+) vertices (\d+) (\d+))?', test, re.M):
        t, y, l, lh, r, rh, dl, dr, nl, nr = map(float, m.groups('0'))
        if m[7] and not (nl and nr):
            raise ValueError('missing shoe geometry')
        if not all(map(isfinite, (t, y, l, lh, r, rh, dl, dr))):
            raise ValueError('non-finite contact')
        if max(abs(dl), abs(dr)) > 3.002:
            raise ValueError('excessive correction')
        peak = max(peak, abs(dl), abs(dr))
        poses[t] = y, ((l, lh, dl), (r, rh, dr))
    raw, fitted = [], []
    times = list(poses)
    for start, end in zip(times, times[1:]):
        y, a = poses[start]
        z, b = poses[end]
        dt = end - start
        if -240 < y < z < 265 and 0.004 < dt <= 0.105 and 215 < (z-y)/dt < 280:
            for (p, h, u), (q, k, v) in zip(a, b):
                if 0 < min(h, k) and max(h, k) < 7.125:
                    raw.append(abs(q-p)/dt)
                    fitted.append(abs(q+v-p-u)/dt)
    print('contacts', len(raw), 'peak', peak)
    if len(raw) < 6:
        raise ValueError('insufficient contact samples')
    for stat in (mean, median):
        print(stat.__name__, round(stat(raw), 2), '->', round(stat(fitted), 2))
        if stat(fitted) >= 0.9 * stat(raw):
            raise ValueError('insufficient drift reduction')
    check_arms(test)
    print('low stride median us', [median(map(float, re.findall(r'CI_FERAL gait 1 .* us (\S+)', s)))
                                   for s in (control, test)])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', nargs=2, type=Path)
    check(*(p.read_text(errors='replace') for p in parser.parse_args().logs))
