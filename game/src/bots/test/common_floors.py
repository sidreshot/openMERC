#!/usr/bin/python3
"""Check real pursuit after the survivor changes floor in common_floors.cfg.

Repeat with the first omsetpos at t12.5, fixedtime 100000 and alert_ticks 1
for a wedged fourth fighter. Inspect displacement, not just reported speed:
PMove can return a nonzero speed at the same position on every sample.
Use --front with shamble, plant, windup and the t20 move to require
all four to land a hit in the final second on each floor.
Add --clean-ascent to reject even one return to the lower floor. Repeat
with +attack at t10.9 and -attack at t11.5 to vary the arrival order.
"""
import argparse
import math
import re
import sys
from pathlib import Path


def check(path, front=False, clean_ascent=False):
    text = Path(path).read_text(errors='replace')
    if ('ShutdownGame' not in text or 'godmode ON' not in text or
            re.search('SnapPosition|ERROR:|ZOMBIE WINS|Segmentation fault', text)):
        return False
    phases = re.split(r'(?m)^omsetpos ', text)
    if len(phases) != 3 or not phases[1].startswith('320.0 -704.0') or not phases[2].startswith('168.0 -96.0'):
        return False
    ids = set(re.findall(r'CI_FRAME ent (\d+).*?target 1', phases[0]))
    passed = len(ids) == 4
    for label, phase, goal in zip(('up', 'down'), phases[1:], ((320, -704, 160), (168, -96, 24))):
        swings = set(re.findall(r'CI_HIT ent (\d+) target 1 ', phase))
        if front:
            last = max((float(t) for t in re.findall(r'CI_POS ent \d+ t ([\d.]+)', phase)), default=0)
            active = {e for e, t in re.findall(r'CI_HIT ent (\d+) target 1 t ([\d.]+)', phase)
                      if last - 1 < float(t) <= last}
            print(path, label, 'last second through', last, 'hit', sorted(active), 'missing', sorted(ids - active))
            passed &= active == ids
        reached = set()
        for ent in ids:
            # Reaching the floor and swinging once must not hide a later
            # deadlock behind the first attacker at the foot of the stairs.
            stalled = None
            positions = {t: tuple(map(int, xyz.split())) for t, xyz in re.findall(
                rf'CI_POS ent {ent} t ([\d.]+) at \(([^)]+)\)', phase)}
            for state, t, dist in re.findall(
                    rf'CI_FRAME ent {ent} state (\w+) t ([\d.]+) dist ([\d.]+)', phase):
                if state != 'chase' or float(dist) > 120 or t not in positions:
                    stalled = None
                elif stalled is None or math.dist(anchor, positions[t]) > 8:
                    stalled = float(t)
                    anchor = positions[t]
                elif float(t) - stalled >= 3:
                    print(path, label, 'blocked in melee', ent, 'since', stalled)
                    passed = False
                    break
            points = list(positions.values())
            # A follower used to slide off the intermediate landing (z=88),
            # fall back to the courtyard and loop around for another ascent.
            if label == 'up':
                landing = next((i for i, p in enumerate(points) if p[2] >= 88), len(points))
                # An early turn into the stair sidewall can cause repeated
                # hops back onto the lower floor before the first landing.
                hops = sum(a[2] > 32 and b[2] <= 26
                           for a, b in zip(points[:landing], points[1:landing + 1]))
                if hops > 1 or (clean_ascent and hops):
                    print(path, 'returns to stair foot', ent, hops)
                    passed = False
                if landing == len(points) or any(p[2] < 70 for p in points[landing:]):
                    continue
            if len(points) < 10 or ent not in swings or math.dist(points[-1], goal) > 120:
                continue
            if abs(points[0][2] - goal[2]) < 100 or abs(points[-1][2] - goal[2]) > 18:
                continue
            if any(math.dist(a, b) > 165 for a, b in zip(points, points[1:])):
                continue
            reached.add(ent)
        print(path, label, 'reached', sorted(reached), 'missed', sorted(ids - reached))
        passed &= reached == ids and not re.search(r'CI_FRAME .*?target 0', phase)
    return passed


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--front', action='store_true')
    parser.add_argument('--clean-ascent', action='store_true')
    parser.add_argument('logs', nargs='+')
    args = parser.parse_args()
    sys.exit(not all([check(path, args.front, args.clean_ascent) for path in args.logs]))
