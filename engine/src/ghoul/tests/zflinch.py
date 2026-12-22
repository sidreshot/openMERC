#!/usr/bin/python3
"""Use zguard.py's forearm fixtures with zguard=1, zflinch OFF ON left|right."""
import math
import sys

from zguard import read


def seam(lines, hand):
    early = {}
    chase = {}
    for s in lines:
        if s.startswith('CI_ZFLINCH '):
            _, actor, t, arm, wound, age, clip, x, y, z, cost = s.split()
            assert wound == hand and 0 < float(age) < 1.2
            key = actor, float(t), arm, clip
            xyz = tuple(map(float, (x, y, z)))
            assert all(map(math.isfinite, xyz)) and early.setdefault(key, xyz) == xyz
        if s.startswith('CI_ZGUARD '):
            _, actor, t, arm, age, ready, x, y, z = s.split()
            assert arm == hand
            chase[actor, float(t)] = tuple(map(float, (x, y, z)))
    actor, t = min(chase, key=lambda k: k[1])
    last = early[actor, round(t - .1, 4), hand, 'STD_A_DWN_P_2']
    assert (actor, round(t - .2, 4), hand, 'STD_RAIM_N_MRS_2') in early
    return math.dist(last, chase[actor, t]), early


def check(old, new, side):
    a, _ = read(old)
    b, _ = read(new)
    for prefix in ('CI_POS ', 'CI_FEET ', 'CI_WIND ', 'CI_HIT ', 'G3 zones ', 'OMBULLET ', 'CI_ZGUARD '):
        rows = [s for s in a if s.startswith(prefix)]
        assert rows and rows == [s for s in b if s.startswith(prefix)], prefix
    hand = {'left': '0', 'right': '1'}[side]
    assert ('G3 zones 12 ' if hand == '0' else 'G3 zones 11 ') in '\n'.join(b)
    before, low = seam(a, hand)
    after, high = seam(b, hand)
    assert low.keys() == high.keys() and before > 15 and after < 5
    print(side, 'wrist displacement on pursuit restart', before, '->', after)


if __name__ == '__main__':
    check(*sys.argv[1:])
