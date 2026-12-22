#!/usr/bin/python3
"""Compare paired nycctf1 logs with om_botdebug 7, g3_debug and om_shotdebug.
Use Preview, ZMotion and ZReady on both. Shoot from 114 584 69 with yaw
-102 (left) or -100 (right), pitch 11, t16.10–16.36 at vid_maxfps 10.
Pass OFF ON left|right|control; control is a miss, other zone or default.
"""
import math
import sys
from pathlib import Path


def read(path):
    text = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in text and 'ERROR:' not in text
    lines = text.splitlines()
    poses = {}
    for s in lines:
        if s.startswith('CI_ZM '):
            _, actor, gait, clip, t, age, phase, left, right, z, bank, cost = s.split()
            assert all(math.isfinite(float(x)) for x in (t, age, phase, left, right, z, bank, cost))
            key = actor, t, clip, gait, age, phase
            sample = float(left), float(right)
            assert poses.setdefault(key, sample) == sample, s
    assert poses and 'OMBULLET ' in text
    return lines, poses


def check(old, new, side):
    a, before = read(old)
    b, after = read(new)
    for prefix in ('CI_POS ', 'CI_FEET ', 'CI_WIND ', 'CI_HIT ', 'G3 zones ', 'OMBULLET '):
        rows = [s for s in a if s.startswith(prefix)]
        assert rows == [s for s in b if s.startswith(prefix)], prefix
        assert rows or prefix == 'G3 zones ', prefix
    guards = {}
    for s in b:
        if not s.startswith('CI_ZGUARD '):
            continue
        _, actor, t, hand, age, ready, x, y, z = s.split()
        assert all(math.isfinite(float(v)) for v in (age, ready, x, y, z))
        sample = int(hand), float(age), float(ready), float(x)
        assert guards.setdefault((actor, t), sample) == sample
    paired = before.keys() & after.keys()
    assert paired and len({k[0] for k in paired}) > 1
    changed = []
    strikes = 0
    for key in paired:
        actor, t, clip = key[:3]
        if clip == 'strike':
            strikes += 1
        if before[key] == after[key]:
            continue
        hand, age, ready, x = guards[actor, t]
        assert clip in ('walk', 'run', 'limp') and 0 < age < 1.2 and ready < 1, key
        assert before[key][1-hand] == after[key][1-hand], key
        changed.append(abs(before[key][hand] - after[key][hand]))
    assert strikes
    if side == 'control':
        assert not guards and not changed
    else:
        hand = ('left', 'right').index(side)
        zones = [int(s.split()[2]) for s in b if s.startswith('G3 zones ')]
        assert zones in ([10], [12]) if not hand else zones in ([9], [11])
        assert {v[0] for v in guards.values()} == {hand}
        assert any(.25 <= age <= .8 and not ready and (x if hand else -x) > 3
                   for _, age, ready, x in guards.values())
        assert any(ready == 1 or age >= 1.2 for _, age, ready, _ in guards.values())
        assert len(changed) >= 3 and max(changed) > 5
    print(new, side, 'matched', len(paired), 'changed', len(changed), 'unchanged strikes', strikes)


if __name__ == '__main__':
    check(*sys.argv[1:])
