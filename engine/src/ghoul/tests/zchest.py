#!/usr/bin/python3
"""Compare nycctf1 Preview om_botdebug 7 logs, zchest off/on, cap 10.

Use zguard.py's fixture with yaw -103 pitch 11 and om_fxview 173 377 54 3 180.
Control shots: -100 11 (arm), -103 15 (leg), -140 11 (wall).
"""
import math
import sys
from pathlib import Path


def read(path):
    text = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in text and 'ERROR:' not in text
    return text.splitlines()


def check(old, new, shot='chest'):
    a, b = read(old), read(new)
    for prefix in ('G3 zones ', 'OMBULLET ', 'CI_POS ', 'CI_FEET ', 'CI_WIND ', 'CI_HIT ',
                   'CI_ZLEG ', 'CI_ZAIR ', 'CI_ZGUARD ', 'CI_ZLIMP '):
        rows = [s for s in a if s.startswith(prefix)]
        assert rows == [s for s in b if s.startswith(prefix)], prefix
        if prefix in ('OMBULLET ', 'CI_POS ', 'CI_FEET ', 'CI_WIND ', 'CI_HIT '):
            assert rows, prefix
    marker = {'chest': 'G3 zones 7 exit 8 ', 'arm': 'G3 zones 11 ',
              'leg': 'G3 zones 18 ', 'wall': 'OMBULLET worldspawn '}[shot]
    assert sum(s.startswith(marker) for s in b) == 1
    assert not any(s.startswith('CI_ZCHEST ') for s in a)
    poses = {}
    for line in b:
        if line.startswith('CI_ZCHEST '):
            _, actor, t, age, clip, x, y, z, low, us = line.split()
            assert shot == 'chest' and actor == '64' and float(low) == 0
            xyz = tuple(map(float, (x, y, z)))
            assert all(map(math.isfinite, xyz)) and 0 < float(age) <= .5
            assert abs(float(t) - float(age) - 17.4) < .001
            if float(age) <= .2:
                assert clip == 'STD_SUNHURT_BK_MRS_2', clip
            assert poses.setdefault(float(age), xyz) == xyz
    if shot == 'chest':
        assert set(poses) == {.1, .2, .3, .4}, poses
        assert poses[.1][1] > poses[.2][1] > poses[.3][1]
        assert poses[.1][1] > 4 and poses[.3][1] < -1 and poses[.3][2] < -2
        assert math.dist(poses[.4], (0, 0, 0)) < math.dist(poses[.3], (0, 0, 0))
        assert any(s.startswith('CI_ZM 64 1 run 18.') for s in b)
    print(shot, poses)


if __name__ == '__main__':
    check(*sys.argv[1:])
