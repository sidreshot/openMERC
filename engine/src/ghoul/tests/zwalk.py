#!/usr/bin/python3
"""Check a nycctf1 yard crossing, om_botdebug 7, upright + ZMotion + ZWalk.

Move out of sight to 224 -600 25 at 12.5, view from 200 60 32 facing -X
until 20.5. Check cadence on one log, or compare two runs at cap 10
with cl_omshotframes 129..192 for exact phase repeatability. When testing
ZSole or ZSettle, query om_survival_common_zsole and om_survival_common_zsettle
after launching the map.
"""
import math
from pathlib import Path
import sys


def read(path):
    text = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in text and 'Bad InitialSnapPosition' not in text
    samples = {}
    legs = set()
    fit = '"om_survival_common_zsole" is "1"' in text
    settle = '"om_survival_common_zsettle" is "1"' in text
    soles = {}
    walk = None
    for row in text.splitlines():
        if row.startswith('CI_ZWALK '):
            _, actor, gait, stamp, *_ = row.split()
            walk = (actor, gait, stamp)
        elif row.startswith('CI_ZM '):
            _, actor_id, style, mode, time, _, phase, *_ = row.split()
            key = (actor_id, style, time)
            assert mode == 'walk' and key == walk, ('missing walk', row)
            assert samples.setdefault(key, phase) == phase, ('draw passes disagree', key)
        elif row.startswith('CI_ZSOLE '):
            _, actor, stamp, gait, side, floor, old, new, dx, dy = row.split()
            k = ((actor, gait, stamp), side)
            assert fit and math.hypot(float(dx), float(dy)) < .001, ('sole drift', row)
            pair = float(old), float(new)
            assert soles.setdefault(k, pair) == pair, ('sole passes disagree', row)
            # CI_ZSOLE prints thousandths. Compare at that precision so
            # 8.123 -> 8.124 is exactly one unit of log rounding.
            assert pair[1] >= -.01 and round(pair[1] - abs(pair[0]), 3) <= .001, ('floor contact', row)
        elif row.startswith('CI_ZLEG '):
            _, actor, gait, _, side, stamp, _, gap, knee, x, y, z = row.split()
            legs.add(((actor, gait, stamp), side))
            if float(gap) <= 2 and ((actor, gait, stamp), side) not in soles:
                assert not any(map(float, (knee, x, y, z))), ('support moved', row)
            assert float(gap) + float(z) < 13, ('sprint heel', row)
    assert {k[1] for k in samples} == {'1', '2', '3'}
    assert legs == {(k, side) for k in samples for side in ('0', '1')}
    if fit:
        planted = {k for k, _ in soles}
        assert planted <= samples.keys() and len(planted) >= .9 * len(samples)
        assert soles.keys() == {(k, side) for k in planted for side in ('0', '1')}
        for gait in ('1', '2', '3'):
            keys = [k for k in planted if k[1] == gait]
            if settle:
                worst = max(abs(min(soles[k, '0'][1], soles[k, '1'][1])) for k in keys)
                assert worst <= .1, ('both feet airborne', gait, worst)
            error = [sum(abs(min(soles[k, '0'][j], soles[k, '1'][j])) for k in keys) for j in (0, 1)]
            assert error[1] < .5 * error[0], ('insufficient support', gait, error)
            print(path, 'gait', gait, 'mean absolute gap before/after', *(round(e / len(keys), 3) for e in error))
    # The upright approach loops in 600 ms. At high caps two recordings
    # can sample disjoint subframes. Check every sample against its clock.
    for actor in sorted({k[0] for k in samples}):
        track = [(float(t), float(f)) for (i, _, t), f in samples.items() if i == actor]
        t0, f0 = track[0]
        assert len(track) >= 10 and track[-1][0] - t0 >= .6
        drift = max(abs(math.remainder(f - f0 - (t - t0) / .6, 1)) for t, f in track)
        assert drift <= .0011, ('cadence drift', actor, drift)
        print(path, actor, 'samples', len(track), 'max phase error', round(drift, 6))
    return samples


if __name__ == '__main__':
    if len(sys.argv) not in (2, 3):
        sys.exit('usage: zwalk.py LOG [REPEAT]')
    a = read(sys.argv[1])
    if len(sys.argv) == 2:
        sys.exit(0)
    b = read(sys.argv[2])
    common = a.keys() & b.keys()
    for gait in ('1', '2', '3'):
        matched = [k for k in common if k[1] == gait]
        assert len(matched) >= 10, ('not enough common frames', gait)
        for key in sorted(matched):
            assert a[key] == b[key], ('phase drift', key, a[key], b[key])
        print('gait', gait, 'repeatable phases', len(matched))
