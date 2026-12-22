#!/usr/bin/python3
"""Check common_sight.cfg: the corner blocks sight at 24.30, not 24.40.
For --hidden add om_after t23.15 "cmd omsetpos 320 -704 164 180 0" before map.
For --shot instead add om_after t22.7 "+attack" and om_after t23.0 "-attack"
on separate lines before map. Use --control only for the original quiet route.
"""
import argparse
import re
from decimal import Decimal
from pathlib import Path


def check(path, args):
    text = path.read_text(errors='replace')
    if ('ShutdownGame' not in text or 'omsetpos -37.0 1105.0 56.0' not in text or
            re.search(r'ERROR:|SnapPosition|CI_HEARD|CI_HURT|ZOMBIE WINS', text) or
            ('CI_NOISE' in text) != args.shot):
        print(path, 'incomplete run, bad placement or non-visual stimulus')
        return False
    states = re.findall(r'CI_STATE ent 64 (\w+) t ([\d.]+)', text)
    holds = re.findall(r'CI_HOLD ent 64 t ([\d.]+) at \(([^)]+)\) speed (\S+)', text)
    sight = re.findall(r'CI_NEAR ent 64 target 1 t ([\d.]+) dist (\S+) visible ([01])', text)
    hits = re.findall(r'CI_HIT ent 64 target 1 t ([\d.]+)', text)
    print(path, 'near', sight, 'states', states[:3], 'first hit', hits[:1])
    if args.hidden:
        return (not states and not holds and not hits and len(sight) == 1 and
                sight[0][0] == '24.30' and sight[0][2] == '0' and
                'omsetpos 320.0 -704.0 164.0' in text and
                'CI_FRAME ent 64 state idle t 27.70 dist -1.0' in text)
    if args.shot:
        # The hearing hook arms alert directly, without a CI_STATE alert line.
        return ('CI_NOISE ent 64 kind 1 target 1 t 24.00 ' in text and not sight and
                states[:2] == [('chase', '24.30'), ('attack', '24.70')] and
                hits[:1] == ['24.80'])
    start = Decimal('24.30' if args.control else '24.40')
    chase = start + Decimal('0.30')
    if states[:2] != [('alert', str(start)), ('chase', str(chase))]:
        return False
    if args.control:
        if sight:
            return False
    elif ([(t, v) for t, _, v in sight] != [('24.30', '0'), ('24.40', '1')] or
          not 0 < float(sight[1][1]) < float(sight[0][1]) <= 64):
        return False
    return ('CI_FRAME ent 64 state idle t 24.10 dist -1.0' in text and
            [Decimal(t) for t, _, _ in holds] == [start + Decimal(i) / 10 for i in range(4)] and
            len({pos for _, pos, _ in holds}) == 1 and all(float(v) == 0 for _, _, v in holds) and
            len(states) >= 3 and states[2][0] == 'attack' and bool(hits) and
            chase <= Decimal(states[2][1]) <= Decimal(hits[0]) <= chase + Decimal('0.50'))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--control', action='store_true')
    mode.add_argument('--hidden', action='store_true')
    mode.add_argument('--shot', action='store_true')
    parser.add_argument('logs', type=Path, nargs='+')
    args = parser.parse_args()
    raise SystemExit(not all([check(path, args) for path in args.logs]))
