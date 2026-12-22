#!/usr/bin/python3
"""Run --scene [--shot] into a fresh -user/test.cfg; +exec test.cfg on nycctf1.
Check the resulting logs without --scene. Also run common_upper.py on an
unmodified assault launch: this four-infected fixture replaces the map setup.
"""
import argparse
from pathlib import Path

import common_floors
from common_contact import contacts


def scene(shot):
    here = Path(__file__).resolve().parent
    menus = here.parents[3] / 'data/base/menus'
    # Preserve the profile's execution order but don't start a normal wave
    # or let the preview override the test spawn and four-bot roster.
    for profile in ('assault', 'defense', 'preview'):
        for line in (menus / f'om_survival_{profile}.cfg').read_text().splitlines():
            if line.startswith('set om_survival_common_') or line == 'exec menus/om_survival_pursuit.cfg':
                print(line)
    print('set g3_debug 1')
    if shot:
        print('om_after t10.9 "+attack"')
        print('om_after t11.5 "-attack"')
    print((here / 'common_floors.cfg').read_text().replace('om_botdebug 4', 'om_botdebug 8'))


def check(path):
    if not common_floors.check(path, front=True, clean_ascent=True):
        return False
    # A parked attacker can still register long-range hits in older profiles.
    # Measure the actual impact, not the windup distance one tick earlier.
    _, hits = contacts(path)
    gaps = [gap for rows in hits.values() for _, gap, *_ in rows]
    print(path, 'contacts', len(gaps), 'max horizontal gap', round(max(gaps), 2))
    return len(hits) == 4 and max(gaps) <= 48.02


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--scene', action='store_true')
    parser.add_argument('--shot', action='store_true')
    parser.add_argument('logs', nargs='*', type=Path)
    args = parser.parse_args()
    if args.scene and not args.logs:
        scene(args.shot)
    elif args.logs and not args.scene and not args.shot:
        raise SystemExit(not all([check(p) for p in args.logs]))
    else:
        parser.error('provide --scene [--shot] or one or more logs')
