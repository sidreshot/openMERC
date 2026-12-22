#!/usr/bin/python3
"""Check repeated nycctf1 Preview leg shots, zchest.py fixture -103 15.

Use om_botdebug 7, zlegs, zlimp and zlimp_clock at cap 10. Pass one or
more logs with the same view of the wounded Common through its first strike.
"""
import math
import sys
from pathlib import Path


def check(path):
    lines = Path(path).read_text(errors='replace').splitlines()
    assert any('ShutdownGame' in s for s in lines)
    assert sum(s.startswith('G3 zones 18 ') for s in lines) == 1
    assert any(s.startswith('CI_ZM 64 1 strike 20.6000 ') for s in lines)
    phases, clocks, contacts, legs = {}, {}, {}, {}
    for s in lines:
        if s.startswith('CI_ZM 64 1 limp '):
            v = s.split()
            t, f = float(v[4]), float(v[6])
            if 17.9 <= t <= 20.5:
                assert phases.setdefault(t, f) == f, (t, f)
        elif s.startswith('CI_ZLIMPCLOCK 64 '):
            raw, t, start, duration = map(float, s.split()[2:])
            assert math.isfinite(raw) and duration > 0
            assert clocks.setdefault(round(t, 4), (start, duration)) == (start, duration)
        elif s.startswith('CI_ZLIMP 64 '):
            t, side, *pose = map(float, s.split()[2:])
            assert side == 0 and all(map(math.isfinite, pose))
            assert contacts.setdefault(t, pose) == pose
        elif s.startswith('CI_ZLEG 64 1 0 '):
            side, t, *pose = map(float, s.split()[4:])
            assert all(map(math.isfinite, pose))
            assert legs.setdefault((t, side), pose) == pose
    times = [i / 10 for i in range(179, 206)]
    assert sorted(phases) == times
    for a, b in zip(times, times[1:]):
        step = math.remainder(phases[b] - phases[a], 1)
        assert 0 < step < .15, (path, a, b, step)
    assert set(times) <= clocks.keys() and 20.6 not in clocks
    for t in times:
        start, duration = clocks[t]
        assert abs(math.remainder(phases[t] - (t - start) / duration, 1)) < .001, t
        for side in (0, 1):
            assert legs[t, side][0] == phases[t]
    assert max(contacts[t][1] for t in times) > .9
    assert max(contacts[t][2] for t in times) > 0
    print(path, len(times), 'snapshots, phase', phases[times[0]], 'to', phases[times[-1]])
    return phases, contacts, legs


if __name__ == '__main__':
    baseline = check(sys.argv[1])
    for name in sys.argv[2:]:
        for label, a, b in zip(('phase', 'load', 'legs'), baseline, check(name)):
            assert a == b, (name, label, next(k for k in a.keys() | b.keys() if a.get(k) != b.get(k)))
