#!/usr/bin/python3
"""nycctf1 Preview, 12 common, om_botdebug 5, stationary upstairs with godmode to t55.
Use --mass for 50 common through t80. Check the first yard crossing per body,
not the number of path queries. Score the upstairs queue separately at scale.
"""
import argparse
import math
import re
from pathlib import Path
from common_horde import tracks


def check(path, mass=False):
    text = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in text and 'godmode ON' in text and 'base anchor (128 1892 138)' in text
    assert not re.search(r'Bad InitialSnapPosition|ERROR:|ZOMBIE WINS', text)
    bodies = tracks(text)
    assert len(bodies) == (50 if mass else 12)
    groups = {'west': set(), 'east': set()}
    arrived = {}
    turned_back = set()
    for ent, seq in bodies.items():
        crossing = next(((t, x) for t, (x, y, z) in seq if 800 <= y <= 960), None)
        if not crossing:
            continue
        tick, x = crossing
        if x < 0:
            groups['west'].add(ent)
            if any(t < tick and px >= 500 and 250 <= py <= 750 for t, (px, py, _) in seq):
                turned_back.add(ent)
        elif x > 220:
            groups['east'].add(ent)
        for t, (_, y, z) in seq:
            if t > tick and y > 1880 and abs(z - 152) <= 18:
                arrived[ent] = t
                break
    hits = {ent for ent, t in re.findall(r'CI_HIT ent (\d+) target 1 t ([\d.]+)', text)
            if ent in arrived and float(t) >= arrived[ent]}
    print(path, 'crossings', groups, 'upstairs', len(arrived), 'attackers', sorted(hits))
    assert all(len(g) >= (5 if mass else 2) for g in groups.values()), 'no second group through the yard'
    assert not turned_back, f'abandoned east approach: {sorted(turned_back)}'
    if mass:
        assert groups['west'] | groups['east'] == set(bodies), 'missing yard crossings'
        assert all(any(math.dist(pos, (128, 1892, 138)) <= 384 for _, pos in seq)
                   for seq in bodies.values()), 'stranded on approach'
        assert len(arrived) >= 16 and all(g & arrived.keys() for g in groups.values()), 'lost upstairs arrivals'
        return
    assert set(arrived) == set(bodies), 'stranded attackers'
    assert all(g & hits for g in groups.values()), 'no contact from one group'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mass', action='store_true')
    parser.add_argument('logs', nargs='+')
    args = parser.parse_args()
    for log in args.logs:
        check(log, args.mass)
