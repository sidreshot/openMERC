#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare OFF ON left|right on the 10 Hz zguard.py Preview fixture.
Use zmotion.cfg, aim -103 15 or -101 15, view 119 516 66 6 254.
Only om_survival_common_zoutrigger changes. Sample through t21.
"""
import math
import sys

from zguard import read


def track(lines, hand):
    poses = {}
    for line in lines:
        if not line.startswith('CI_ZOUT '):
            continue
        _, actor, t, arm, load, ready, x, y, z, us = line.split()
        assert actor == '64' and int(arm) == hand
        sample = tuple(map(float, (load, ready, x, y, z)))
        assert all(map(math.isfinite, sample)) and math.isfinite(float(us))
        assert poses.setdefault(t, sample) == sample
    return poses


def check(old, new, side):
    a, before = read(old)
    b, after = read(new)
    leg = ('left', 'right').index(side)
    hand = 1 - leg
    assert '"om_survival_common_zoutrigger" is "0"' in a
    assert '"om_survival_common_zoutrigger" is "1"' in b
    assert [int(s.split()[2]) for s in b if s.startswith('G3 zones ')] == [[18], [20]][leg]
    for tag in ('CI_POS ', 'CI_FEET ', 'CI_WIND ', 'CI_HIT ', 'G3 zones ', 'OMBULLET ',
                'CI_ZLEG ', 'CI_ZLIMP ', 'CI_COMBO ', 'CI_ZFREE '):
        rows = [s for s in a if s.startswith(tag)]
        assert rows and rows == [s for s in b if s.startswith(tag)], tag
    low, high = track(a, hand), track(b, hand)
    assert low.keys() == high.keys() and before.keys() == after.keys()
    assert set(low) == {k[1] for k in before if k[0] == '64' and k[2] == 'limp'}
    for key, pose in before.items():
        if pose != after[key]:
            actor, t, clip = key[:3]
            assert actor == '64' and clip == 'limp' and pose[leg] == after[key][leg], key
    raises = []
    for t, (load, ready, x, y, z) in high.items():
        assert (load, ready) == low[t][:2]
        if load == 0 and ready < .99:
            assert high[t] == low[t]
        if ready >= .9999:
            assert math.dist((x, y, z), low[t][2:]) < .02
        if load >= .9 and not ready:
            raises.append(((x - low[t][2]) * (1 if leg else -1), z - low[t][4]))
    assert len(raises) >= 2 and max(dx for dx, dz in raises) > 2 and max(dz for dx, dz in raises) > 3
    assert any(p[1] >= .9999 for p in high.values()) and any(not p[0] for p in high.values())
    # A late wrist snap can pass both the plant and release checks.
    times = sorted(high, key=float)
    steps = [math.dist(high[a][2:], high[b][2:]) for a, b in zip(times, times[1:])
             if abs(float(b) - float(a) - .1) < .001 and not high[a][1]]
    assert max(steps) < 17.5, max(steps)
    print('max wrist travel through wind-up onset per 100 ms', round(max(steps), 3))
    print(new, side, len(high), 'limp poses, loaded wrist deltas (out, up)',
          [(round(x, 3), round(z, 3)) for x, z in raises])


if __name__ == '__main__':
    check(*sys.argv[1:])
