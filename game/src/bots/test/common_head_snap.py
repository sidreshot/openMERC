#!/usr/bin/python3
"""Matched common_wander.py --sight logs with common_slouch/hold_pose 1,
common_head_snap 0 then 1, om_botdebug 6. Render the caller in the yard
at t33.4–35.3 with om_fxview '247 -431 55 2 43 0 0'.
"""
import argparse
from pathlib import Path
import re
from statistics import median


def check(before, after):
    old, new = [p.read_text(errors='replace') for p in (before, after)]
    for text in (old, new):
        if 'ShutdownGame' not in text or re.search(r'ERROR:|SnapPosition|too many pending', text):
            raise ValueError('invalid run')
    for name in ('HOLD', 'HEARD', 'STATE', 'WIND', 'HIT'):
        a, b = [re.findall('^CI_' + name + ' .*', text, re.M) for text in (old, new)]
        if not a or a != b:
            raise ValueError(f'{name} changed or missing')
    if 'CI_LOOK ' in old or 'CI_NECK ' in old:
        raise ValueError('control used head tracking')
    alert = re.search(r'CI_STATE ent (\d+) alert t ', new)
    if not alert:
        raise ValueError('no sight alert')
    caller = alert[1]
    rows = re.findall(rf'CI_LOOK ent {caller} frame (\d+) hold (\d) body (\S+) aim (\S+) turn (\S+)', new)
    held = [(int(f), float(b), float(a), float(t)) for f, h, b, a, t in rows if h == '1']
    if len({f for f, *_ in held}) < 2:
        raise ValueError('no independent head turn during alert')
    if max(abs(b - held[0][1]) for _, b, _, _ in held) > .1:
        raise ValueError('torso rotated during the hold')
    if max(abs(t) for _, _, _, t in held) < 12:
        raise ValueError('no visible snap')
    for _, body, aim, turn in held:
        if abs((body + turn - aim + 180) % 360 - 180) > 1:
            raise ValueError('head not aligned to caller aim')
    release = [int(f) for f, h, *_ in rows if h == '0']
    if not release or min(release) <= held[-1][0] or len(set(release)) > 1:
        raise ValueError('bad release into sprint')
    neck = re.findall(r'CI_NECK gait (\d+) turn (\S+) vertices (\d+) moved (\S+) us (\S+)', new)
    if not neck or not any(abs(float(t)) > 12 and int(n) > 10 and float(d) > 1 for _, t, n, d, _ in neck):
        raise ValueError('head did not move in rendered pose')
    print(after.parent.name, 'caller', caller, 'hold', held[0], held[-1], 'release', release[0],
          'passes', len(neck), 'median us', round(median(float(row[-1]) for row in neck), 2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before', type=Path)
    parser.add_argument('after', type=Path)
    args = parser.parse_args()
    check(args.before, args.after)
