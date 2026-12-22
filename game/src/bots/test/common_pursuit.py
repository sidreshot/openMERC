#!/usr/bin/python3
"""Private nycctf1 pursuit regression. From the repo root, redirect --scene
into a fresh -user/test.cfg, run +exec test.cfg with the pursuit profile
available under base/menus, then pass stdout logs to this script. Repeat
with --scene 49 and --scene 55 to change the order at the lower sill.
"""
import argparse
import math
import re
import sys
from pathlib import Path

import common_horde
import common_rally
from common_contact import contacts


def scene(when, run=None):
    here = Path(__file__).resolve().parent
    menus = here.parents[3] / 'data/base/menus'
    if run:
        print('set cl_run 1')
        print(f'om_after t{when + 0.2:.1f} "+{run}"')
        print(f'om_after t{when + 4.2:.1f} "-{run}"')
    # Load just the AI/animation settings. The normal menu's map command,
    # wave controller and three initial spawns would replace this stress test.
    print('exec menus/om_survival_pursuit.cfg')
    print('set g3_debug 1')
    for name in ('om_survival_defense.cfg', 'om_survival_preview.cfg'):
        for line in (menus / name).read_text().splitlines():
            if line.startswith('set om_survival_common_'):
                print(line)
    print(f'om_after t{when} "cmd omsetpos 168 1566 32 180 0"')
    for line in (here / 'common_horde.cfg').read_text().splitlines():
        if line.startswith('set om_survival_test_player_spot '):
            line = 'set om_survival_test_player_spot "0 2176 152 270"'
        elif line.startswith('set om_botdebug '):
            line = 'set om_botdebug 8' if run else 'set om_botdebug 7'
        elif line.endswith(' "quit"'):
            line = 'om_after t82 "quit"'
        print(line)


def impacts(path):
    # CI_POS can be several server ticks away from a strike. Use the actual
    # pre-godmode damage event, not a nearby pose or the start of a swing.
    text, hits = contacts(path)
    times = {e: iter(t for t, *_ in rows) for e, rows in hits.items()}
    buckets = {s: {} for s in range(70, 80)}
    for e, pt, org in re.findall(r'G3 hit 1\(player\) by (\d+) .* mod 31 pt \((.*?)\) .* org \((.*?)\)', text):
        second = int(next(times[e]))
        if second not in buckets:
            continue
        victim = tuple(map(float, pt.split()))
        if math.dist(victim, (168, 1566, 24)) > 1:
            return False
        x, y = [a - b for a, b in zip(map(float, org.split()[:2]), victim)]
        if not 0 < math.hypot(x, y) <= 48.02:
            return False
        buckets[second][e] = math.degrees(math.atan2(y, x))
    minimum = min(map(len, buckets.values()))
    largest = 0
    for by_ent in buckets.values():
        angles = sorted(by_ent.values())
        if not angles:
            return False
        largest = max(largest, max(b - a for a, b in zip(angles, angles[1:] + [angles[0] + 360])))
    print('impact origins t70-80: min distinct/s', minimum, 'largest empty arc', round(largest, 1))
    return minimum >= 5 and largest < 180


def check(path, step_exit=False, descent=False):
    live = common_horde.check(path, expected=50, attackers=5, front=0)
    route = common_rally.check(path, no_detours=True, max_travel=20, max_stall=4,
                               arrival_radius=256, no_reclimb=True, max_mutual_ticks=15,
                               max_door_pair=1.5, max_gate_ticks=15, no_yard_misses=True)
    if not live:
        return False
    # Two shoulders can separate while a third hull stays above the sill.
    # Check the actual descent, not just the command to move sideways.
    yard = path.read_text(errors='replace').partition('\nomsetpos 168.0 1566.0 32.0')[2]
    tracks = common_horde.tracks(yard)
    # Reaching the yard on top of other runners is not a usable approach.
    # Allow a fall from the upper ledge, but not a sustained second layer.
    longest = (0, None)
    for ent, rows in tracks.items():
        since = None
        for at, (x, y, z) in rows:
            if math.hypot(x - 168, y - 1566) > 120 or z <= 24 + 40:
                since = None
                continue
            if since is None:
                since = at
            if at - since > longest[0]:
                longest = (at - since, ent)
    print('above attack ring: longest seconds', round(longest[0], 2), 'ent', longest[1])
    # A rider on a crouching peer can be below the 40-unit attack cutoff.
    # Require a recent position at courtyard height from every participant.
    off_floor = [e for e, rows in tracks.items() if rows[-1][0] < 80 or abs(rows[-1][1][2] - 24) > 18]
    print('final yard tracks', len(tracks), 'stale or off floor', off_floor)
    drops = {}
    for ent, t in re.findall(r'CI_LINTEL ent (\d+) t ([\d.]+)', yard):
        drops.setdefault(ent, float(t))
    landed = True
    for ent, start in drops.items():
        floor = next((at for at, pos in tracks[ent] if start < at and abs(pos[2] - 24) <= 18), None)
        print('release ent', ent, 'first command', start, 'first floor-height sample', floor)
        if floor is None or floor > start + 2:
            landed = False
    if step_exit:
        steps = re.findall(r'CI_STEP_EXIT ent (\d+) t ([\d.]+)', yard)
        print('shoulder exits', steps)
        if not steps:
            landed = False
        for ent, t in steps:
            if not any(float(t) < at <= float(t) + 2 and abs(pos[2] - 24) <= 18
                       for at, pos in tracks.get(ent, [])):
                landed = False
    if descent:
        falls = re.findall(r'CI_DESCENT ent (\d+) t ([\d.]+)', yard)
        print('clear descent samples', len(falls))
        if not falls:
            landed = False
        for ent, t in falls:
            after = [(at, z) for at, (_, _, z) in tracks.get(ent, []) if float(t) <= at <= float(t) + 0.6]
            # Do not accept stepping back up on a peer before the first landing.
            for i, (at, z) in enumerate(after):
                if abs(z - 24) <= 18:
                    break
                if i and z > after[i - 1][1] + 1:
                    print('reclimbed during descent', ent, after)
                    landed = False
                    break
            else:
                print('no landing after descent', ent, t, after)
                landed = False
    return impacts(path) and route and landed and longest[0] <= 2 and len(tracks) == 50 and not off_floor


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--scene', type=int, choices=(45, 49, 55))
    parser.add_argument('--step-exit', action='store_true', help='require a pinned runner to exit and land')
    parser.add_argument('--descent', action='store_true', help='require a clear drop without climbing back')
    parser.add_argument('logs', type=Path, nargs='*')
    args = parser.parse_args()
    if bool(args.scene) == bool(args.logs):
        parser.error('use --scene or supply logs')
    if args.scene:
        scene(args.scene)
    else:
        sys.exit(not all([check(path, args.step_exit, args.descent) for path in args.logs]))
