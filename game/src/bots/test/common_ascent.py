#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""nycctf1 menu breakaway as in common_preview.py, but quit at t36.
Use --landing-only for the shorter t26 camera run. Check world positions,
not just path lengths: a runner can keep sprinting below the staircase.
"""
import argparse
import re
from pathlib import Path


def check(path, landing_only):
    s = path.read_text(errors='replace')
    before, marker, chase = s.partition('omsetpos 320.0 -704.0')
    if not marker or 'ShutdownGame' not in chase or 'godmode ON' not in before or re.search(
            r'ERROR:|SnapPosition|Segmentation fault|ZOMBIE WINS', s):
        raise ValueError(f'incomplete run: {path}')
    team = set(re.findall(r'CI_FRAME ent (\d+) .* target 1', before))
    hits = set(re.findall(r'CI_HIT ent (\d+) target 1 ', chase))
    passed = len(team) == 3 and (landing_only or hits == team)
    print(path.parent.name, 'hits', sorted(hits))
    for e in sorted(team):
        points = [(float(t), int(z)) for t, z in re.findall(
            rf'CI_POS ent {e} t (\S+) at \(-?\d+ -?\d+ (-?\d+)\)', chase)]
        landing = next((i for i, (t, z) in enumerate(points) if z >= 88), len(points))
        drops = [t for (_, a), (t, b) in zip(points[:landing], points[1:landing + 1])
                 if a > 32 and b <= 26]
        targets = set(re.findall(rf'CI_FRAME ent {e} .* target (\d+)', chase))
        slips = [t for t, z in points[landing:] if z < 70]
        print(e, 'returns', drops, 'landing', points[landing:landing+1],
              'below landing', slips[:1], 'targets', sorted(targets))
        passed &= not drops and not slips and landing < len(points) and targets == {'1'}
    return passed


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--landing-only', action='store_true')
    parser.add_argument('logs', nargs='+', type=Path)
    args = parser.parse_args()
    raise SystemExit(not all([check(p, args.landing_only) for p in args.logs]))
