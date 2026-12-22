#!/usr/bin/python3
"""SUDCTF1 close melee, om_botdebug 7, zcombo + zready + zrecover.
Use the unmodified spawn and three attackers with god mode, cap 60 or higher.
"""
import math
import sys
from collections import defaultdict
from pathlib import Path


def check(path):
    tracks = defaultdict(dict)
    text = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in text
    for line in text.splitlines():
        if line.startswith('CI_COMBO '):
            _, actor, hand, style, play, age, x, y, z, _ = line.split()
            point = tuple(map(float, (x, y, z)))
            assert all(map(math.isfinite, point))
            track = tracks[actor, hand, style, play]
            assert track.setdefault(float(age), point) == point, line
    tested = []
    for key, positions in tracks.items():
        # Require both a real contact pose and the end of a close guard.
        if not any(.07 <= t <= .14 and -p[1] > 15 for t, p in positions.items()):
            continue
        early = [p for t, p in positions.items() if .62 <= t <= .66]
        late = [p for t, p in positions.items() if .75 <= t <= .79 and -p[1] >= 7]
        if not early or not late:
            continue
        travel = max(math.dist(a, b) for a in early for b in late)
        assert travel > 1, ('frozen return', key, travel)
        assert all(-p[1] < 13 for t, p in positions.items() if t >= .4), ('second jab', key)
        tested.append((key, travel))
    actors = {key[0] for key, _ in tested}
    styles = {key[2] for key, _ in tested}
    print(path, 'attacks', len(tested), 'actors', sorted(actors), 'styles', sorted(styles),
          'min travel', round(min((d for _, d in tested), default=0), 2))
    assert len(actors) >= 2 and len(styles) >= 3, 'not enough fully sampled attacks'


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit('usage: zrecover.py DENSE_LOG ...')
    for name in sys.argv[1:]:
        check(name)
