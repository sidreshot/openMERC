#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check zguard.py's 10 Hz Preview fixture, zguard and zflinch enabled.

Pass OFF ON left|right (toggle only ztilt), or a single ON log and
chest|leg for control shots (-103 11 or -103 15 respectively).
"""
import math
import sys

from zflinch import seam
from zguard import read


def check(old, new, side):
    b, after = read(new)
    zone = {'left': 12, 'right': 11, 'chest': 7, 'leg': 18}[side]
    assert sum(s.startswith(f'G3 zones {zone} ') for s in b) == 1
    assert '"om_survival_common_ztilt" is "1"' in b
    samples = {}
    for s in b:
        if not s.startswith('CI_ZTILT '):
            continue
        _, actor, time, hand, age, clip, roll, verts, shift, us = s.split()
        assert actor == '64' and hand == {'left': '0', 'right': '1'}[side]
        assert abs(float(time) - float(age) - 17.4) < .001
        assert int(verts) > 0 and 0 < float(shift) < 6 and math.isfinite(float(us))
        pose = clip, float(roll), float(shift)
        assert samples.setdefault(float(age), pose) == pose
    if side in ('leg', 'chest'):
        assert not samples and old is None
        if side == 'chest':
            assert any(s.startswith('CI_ZNOD 64 ') for s in b)
        print(new, side, 'no tilt')
        return
    a, before = read(old)
    assert not any(s.startswith('CI_ZTILT ') for s in a)
    assert before == after
    for tag in ('CI_POS ', 'CI_FEET ', 'CI_WIND ', 'CI_HIT ', 'G3 zones ', 'OMBULLET ',
                'CI_ZLEG ', 'CI_ARMDRIVE ', 'CI_ZGUARD '):
        rows = [s for s in a if s.startswith(tag)]
        assert rows and rows == [s for s in b if s.startswith(tag)], tag
    hand = '0' if side == 'left' else '1'
    jump_a, wrists_a = seam(a, hand)
    jump_b, wrists_b = seam(b, hand)
    assert max(jump_a, jump_b) < 5 and wrists_a.keys() == wrists_b.keys()
    # Only the blended idle frame varies under load even OFF/OFF
    # (0.2445 units). Keep the shuffle and return to chase exact.
    drift = 0
    for key, xyz in wrists_a.items():
        delta = math.dist(xyz, wrists_b[key])
        if key[1] == 17.8 and key[3] == 'STD_A_DWN_P_2':
            assert delta <= .25, (key, delta)
            drift = max(drift, delta)
        else:
            assert delta == 0, (key, delta)
    assert set(samples) == {.1, .2, .3, .4}, samples
    first, second, rebound, end = [samples[t][1] * (-1 if side == 'left' else 1) for t in sorted(samples)]
    assert 15 >= first > 13 and 0 < second < first and -5 < rebound < end < 0
    assert any(s.startswith('CI_ZGUARD 64 17.9000 ') for s in b)
    print(new, side, samples, 'idle wrist delta', round(drift, 6))


if __name__ == '__main__':
    if len(sys.argv) == 3:
        check(None, *sys.argv[1:])
    else:
        check(*sys.argv[1:])
