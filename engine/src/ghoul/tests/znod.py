#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check paired zchest.py runs with ZChest enabled, ZNod off/on, cap 10.

Use the same camera, aim and shot tick in both runs. Pass OFF ON [arm|leg]
for the negative controls, or just OFF ON for the chest shot.
"""
import math
import sys

from zchest import read


def check(old, new, shot='chest'):
    a, b = read(old), read(new)
    for tag in ('G3 zones ', 'OMBULLET ', 'CI_POS ', 'CI_FEET ', 'CI_HIT ', 'CI_WIND ',
                'CI_ARMDRIVE ', 'CI_ZLEG ', 'CI_ZGUARD ', 'CI_ZLIMP ', 'CI_COMBO '):
        rows = [line for line in a if line.startswith(tag)]
        assert rows == [line for line in b if line.startswith(tag)], tag
        if tag in ('OMBULLET ', 'CI_POS ', 'CI_FEET '):
            assert rows, tag
    marker = {'chest': 'G3 zones 7 exit 8 ', 'arm': 'G3 zones 11 ', 'leg': 'G3 zones 18 '}[shot]
    assert sum(line.startswith(marker) for line in b) == 1
    assert not any(line.startswith('CI_ZNOD ') for line in a)
    assert '"om_survival_common_znod" is "1"' in b
    torso = lambda rows: [s.rsplit(' ', 1)[0] for s in rows if s.startswith('CI_ZCHEST ')]
    assert torso(a) == torso(b)
    poses = {}
    for line in b:
        if line.startswith('CI_ZNOD '):
            _, actor, stamp, age, pitch, count, shift, us = line.split()
            assert actor == '64' and shot == 'chest' and int(count) > 0
            assert abs(float(stamp) - float(age) - 17.4) < .001
            pose = float(pitch), float(shift)
            assert abs(pose[0]) <= 13 and 0 < pose[1] < 6 and math.isfinite(float(us))
            assert poses.setdefault(float(age), pose) == pose
    if shot == 'chest':
        assert set(poses) == {.1, .2, .3, .4}, poses
        assert poses[.1][0] > 10 and poses[.2][0] < poses[.3][0] < 0
        assert 1 < poses[.4][0] < 4
        assert any(s.startswith('CI_ZM 64 1 run 18.') for s in b)
    print(new, shot, poses)


if __name__ == '__main__':
    check(*sys.argv[1:])
