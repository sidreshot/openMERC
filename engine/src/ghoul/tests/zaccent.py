#!/usr/bin/python3
"""Compare two om_botdebug 7 logs differing only in om_survival_common_zaccent.

Use the zrush.py fixture with ZMotion and ZRush on, or nycctf1 with 12
runners and om_fxview "208 -335 57 5 180 0 0" at t11.4-21, cap 10.
"""
import sys
from collections import defaultdict

from zrush import read


def check(old, new):
    a, before, _ = read(old)
    b, after, arms = read(new)
    for tag in ('CI_POS ', 'CI_FEET ', 'CI_WIND ', 'CI_HIT ', 'CI_ZLEG ',
                'CI_COMBO ', 'G3 zones ', 'OMBULLET '):
        rows = [s for s in a if s.startswith(tag)]
        assert rows == [s for s in b if s.startswith(tag)], tag
        if tag in ('CI_POS ', 'CI_FEET ', 'CI_ZLEG '):
            assert rows
    assert before.keys() == after.keys()
    weights = {}
    guarded = set()
    for s in b:
        if s.startswith('CI_ZACCENT '):
            _, actor, gait, time, age, left, right, ready = s.split()
            pair = float(left), float(right)
            assert pair[0] * pair[1] == 0
            assert max(map(abs, pair)) <= 1.001 - float(ready)
            assert weights.setdefault((actor, time, gait, age), pair) == pair
        elif s.startswith('CI_ZGUARD '):
            v = s.split()
            if .14 <= float(v[4]) <= 1.2:
                guarded.add((v[1], v[2], int(v[3])))
    changed = defaultdict(set)
    signs = set()
    for key, pose in after.items():
        actor, time, gait, state, age, phase = key
        assert pose[2:] == before[key][2:]
        pair = weights.get((actor, time, gait, age), (0, 0))
        for hand, w in enumerate(pair):
            if (actor, time, hand) in guarded or state != 'run':
                assert w == 0
            delta = abs(pose[hand] - before[key][hand])
            if w == 0:
                assert delta <= .01, (key, hand, delta)
            if delta > .5:
                changed[gait].add(actor)
                signs.add(w > 0)
    assert len(signs) == 2 and changed
    assert arms and max(angle for angle, drop in arms.values()) < 135
    print(new, 'unique poses', len(after), 'guard samples', len(guarded),
          'changed actors by gait', {g: sorted(ids) for g, ids in changed.items()})


if __name__ == '__main__':
    check(*sys.argv[1:])
