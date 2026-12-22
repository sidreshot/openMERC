#!/usr/bin/python3
"""Run common_waves.py on nycctf1, om_botdebug 6, g3_debug 1,
contact, claws, wall_shoulder, fan, jamb, jamb_drive and lane on.
Keep the upstairs survivor stationary and protected until t55.
Require sustained close contact, not just multiple windups or arrivals.
"""
import argparse
import math
import re
from pathlib import Path

from common_contact import contacts
from common_waves import check


def front(path):
    if not check(path, upstairs=True, pursuit=True):
        raise ValueError('broken wave pursuit')
    text, hits = contacts(path)
    wave = text.partition('Zombie Survive: wave 3 started, size 12')[2]
    times = {ent: [t for t, *_ in rows if 52 <= t < 55] for ent, rows in hits.items()}
    slots = [{ent for ent, seq in times.items() if any(start <= t < start+1 for t in seq)}
             for start in (52, 53, 54)]
    active = set.intersection(*slots)
    print('sustained front', sorted(active), 'hits', times)
    if len(active) < 3:
        raise ValueError('front still sealed')
    if any(gap > 48.02 for rows in hits.values() for _, gap, *_ in rows):
        raise ValueError('strike outside contact')
    for ent in active:
        if any(not .79 <= b-a <= .91 for a, b in zip(times[ent], times[ent][1:])):
            raise ValueError('interrupted cadence')
    angles = {start: {} for start in (52, 53, 54)}
    strikes = {ent: iter(row[0] for row in rows) for ent, rows in hits.items()}
    for ent, victim, attacker in re.findall(r'G3 hit 1\(player\) by (\d+) .* mod 31 pt \((.*?)\) .* org \((.*?)\)', wave):
        second = int(next(strikes[ent]))
        if ent in active and second in angles:
            x, y = [a-b for a, b in zip(map(float, attacker.split()[:2]), map(float, victim.split()[:2]))]
            angles[second][ent] = math.atan2(y, x)
    for second, by_ent in angles.items():
        if by_ent.keys() != active:
            raise ValueError('missing impact position')
        spread = max(math.degrees(math.acos(math.cos(a-b))) for a in by_ent.values() for b in by_ent.values())
        print(second, 'angle spread', round(spread, 1))
        if spread < 90:
            raise ValueError('no flank attack')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', nargs='+', type=Path)
    for log in parser.parse_args().logs:
        front(log)
