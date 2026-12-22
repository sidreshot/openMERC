#!/usr/bin/python3
"""Compare om_botdebug 7 side runs, om_survival_common_zrush off/on.

Use upright, arm_drive, run_clock and zmotion, nycctf1 Preview,
player 114 584 69 -95 8, om_fxview "233 60 41 2 180 0 0", cap 10.
Include t12–24.5; the third runner arrives late. Pass two log paths.
"""
import math
import statistics
import sys
from pathlib import Path


def read(path):
    lines = Path(path).read_text(errors='replace').splitlines()
    assert any('ShutdownGame' in s for s in lines)
    poses = {}
    arms = {}
    key = None
    for s in lines:
        if s.startswith('CI_ZM '):
            v = s.split()
            key = v[1], v[4], v[2], v[3], v[5], v[6]
            sample = tuple(map(float, v[7:11]))
            assert all(map(math.isfinite, sample)) and poses.setdefault(key, sample) == sample
        elif s.startswith('CI_FOOTXY '):
            v = s.split()
            if not key or key[:2] != (v[2], v[4]) or key[3] != 'run':
                key = None
        elif key and s.startswith('CI_ARMDRIVE '):
            v = s.split()
            if v[6] == '1' and key[2] == v[2]:
                sample = float(v[8]), float(v[10])
                assert all(map(math.isfinite, sample))
                assert arms.setdefault((key, v[4]), sample) == sample
            if v[4] == '1':
                key = None
    return lines, poses, arms


def check(old, new):
    a, before, low = read(old)
    b, after, high = read(new)
    for prefix in ('CI_POS ', 'CI_FEET ', 'CI_WIND ', 'CI_HIT ', 'CI_ZLEG '):
        rows = [s for s in a if s.startswith(prefix)]
        assert rows and rows == [s for s in b if s.startswith(prefix)], prefix
    assert before.keys() == after.keys() and low.keys() == high.keys()
    for key in before:
        assert before[key][2:] == after[key][2:]
        if key[3] != 'run':
            assert before[key] == after[key]
    for gait in '123':
        for hand in '01':
            keys = [k for k in high if k[0][2] == gait and k[1] == hand]
            assert len(keys) >= 12
            old_drop, drop = [statistics.median(d[k][1] for k in keys) for d in (low, high)]
            assert drop < old_drop - 5
            assert min(high[k][1] for k in keys) < 9 and max(high[k][1] for k in keys) > 12
            assert max(high[k][0] for k in keys) < 135
            print(gait, hand, len(keys), 'median shoulder to wrist drop', old_drop, '->', drop)


if __name__ == '__main__':
    check(*sys.argv[1:])
