#!/usr/bin/python3
"""On the common_escape.py --scene east relay fixture, add before map:
om_after t60.05 "cmd omsetpos 0 2176 152 270 0"
Check the return of the runners who stepped into the side room.
"""
import math
import re
import sys
from pathlib import Path

import common_horde


def check(path):
    text = path.read_text(errors='replace')
    if text.count('\nomsetpos ') != 2 or 'ShutdownGame' not in text:
        raise ValueError('expected east sprint, upper return and shutdown')
    yard = text.split('\nomsetpos 168.0 1566.0 32.0')[1]
    prey = {float(t): tuple(map(float, p.split())) for t, p in
            re.findall(r'CI_PREY ent 1 t (\S+) at \((.*?)\)', yard)}
    start = min(t for t, p in prey.items() if t > 60 and p[1] > 2100)
    goal = prey[80]
    if not 61 <= start <= 62 or prey[60][0] < 600 or math.dist(goal, (0, 2176, 152)) > 2:
        raise ValueError('wrong east or upper goal')
    turns = [(a, b) for a, t, b in re.findall(r'CI_POCKET ent (\d+) t (\S+) peer (\d+)', yard)
             if float(t) < start]
    tracks = common_horde.tracks(yard)
    runners = {a for a, b in turns}
    if not any(b in runners for a, b in turns):
        print(path.parent.name, 'no linked turns', turns)
        return False
    arrivals = 0
    returned = set()
    for e, rows in tracks.items():
        after = [(t, p) for t, p in rows if start <= t <= 80]
        if not after or after[-1][0] < 80:
            return False
        arrivals += any(math.dist(p, goal) <= 256 for t, p in after)
        if e in runners:
            exit_time = next((t for t, (x, y, z) in after if x < 240 and 1450 <= y <= 1620 and z <= 48), None)
            print(path.parent.name, e, 'start', after[0], 'door', exit_time, 'end', after[-1])
            if after[0][1][0] >= 530 and exit_time and exit_time <= start + 10 and after[-1][1][0] < 240:
                returned.add(e)
    print('returned', sorted(returned), 'missing', sorted(runners - returned), 'upper arrivals', arrivals)
    return (len(tracks) == 50 and returned == runners and arrivals >= 17 and
            not re.search('cratered|SnapPosition|ERROR:|too many pending', text))


if __name__ == '__main__':
    sys.exit(not (len(sys.argv) > 1 and all([check(Path(p)) for p in sys.argv[1:]])))
