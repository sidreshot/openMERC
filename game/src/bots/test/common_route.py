#!/usr/bin/python3
"""Check a single four-bot nycctf1 pursuit (om_botdebug 4, target 1)."""
import re
import sys
from pathlib import Path


def check(path):
    text = Path(path).read_text(errors='replace')
    if 'solid 1 cells' in text or 'Bad InitialSnapPosition' in text:
        print(path, 'invalid placement')
        return False
    # Intermission moves every client to one origin. Those are not arrivals.
    text = text.split('Zombie Survive: ZOMBIE WINS')[0]
    rows = re.findall(r'CI_FRAME ent (\d+) state (\w+) t ([\d.]+) dist ([-\d.]+) .*?target (\d+)', text)
    swings = set(re.findall(r'CI_HIT ent (\d+) target 1 ', text))
    passed = set()
    # Public slots with the legacy allocator; private slots under horde.
    ids = sorted({e for e, *_ in rows}, key=int)
    if len(ids) != 4:
        print(path, 'expected four infected, found', ids)
        return False
    for ent in ids:
        run = [(state, float(t), float(d), target) for e, state, t, d, target in rows if e == ent]
        if not run:
            continue
        start = next((i for i, a in enumerate(run) if a[0] == 'chase'), None)
        end = next((i for i, a in enumerate(run) if a[0] == 'attack' and 0 < a[2] <= 120), None)
        print(ent, 'start', run[0], 'first melee', run[end] if end is not None else None, 'last', run[-1])
        if start is None or end is None or end <= start or ent not in swings:
            continue
        route = run[start:end + 1]
        if route[-1][1] - route[0][1] > 25 or any(a[3] != '1' or a[2] < 0 for a in route):
            continue
        if any(abs(a[2] - b[2]) > 150 or not 0 < b[1] - a[1] < 0.5 for a, b in zip(route, route[1:])):
            continue
        passed.add(ent)
    print(path, 'reached', len(passed), '/ 4')
    return len(passed) == 4 and not re.search(r'SIGSEGV|Segmentation fault', text)


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit('usage: common_route.py stdout.log [...]')
    sys.exit(not all([check(path) for path in sys.argv[1:]]))
