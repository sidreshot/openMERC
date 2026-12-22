#!/usr/bin/python3
"""Matched campaign logs, 100 ms server samples. Measure hands in the turning torso frame."""
from math import acos, degrees
from pathlib import Path
import sys
from ragdoll_joints import poses, sub, add, unit, cross, dot, length


def arms(frames):
    path = peak = swing = 0
    for i in (0, 6):
        prev = None
        for tick, p in sorted(frames.items()):
            up = unit(sub(add(p[0], p[6]), add(p[3], p[9])))
            fwd = unit(cross(up, sub(p[6], p[0])))
            w = tuple(dot(sub(p[i+2], p[i]), n) for n in (cross(fwd, up), fwd, up))
            a, b = unit(sub(p[i+1], p[i])), unit(sub(p[i+2], p[i+1]))
            flex = degrees(acos(max(-1, min(1, dot(a, b)))))
            if prev:
                assert 0 < tick-prev[0] <= 10
                d = length(sub(w, prev[1]))
                peak = max(peak, d)
                path += d
                swing = max(swing, abs(flex-prev[2]))
            prev = tick, w, flex
    return path, peak, swing


def check(before, after):
    logs = [Path(f).read_text(errors='replace') for f in (before, after)]
    x, y = map(poses, logs)
    assert x and x.keys() == y.keys()
    totals = [0, 0]
    for slot in x:
        assert x[slot][0] == y[slot][0]
        assert all('RD_REST '+slot+' ' in s for s in logs)
        a, b = arms(x[slot]), arms(y[slot])
        print(slot, 'wrist path / max step / max elbow delta', *[tuple(round(v, 2) for v in row) for row in (a, b)])
        totals[0] += a[0]
        totals[1] += b[0]
        assert 3 < b[0] and b[1] < 14 and b[2] < 55, (slot, b)
    return totals


if __name__ == '__main__':
    assert len(sys.argv) > 2 and len(sys.argv) % 2
    pairs = [check(*sys.argv[i:i+2]) for i in range(1, len(sys.argv), 2)]
    old, new = map(sum, zip(*pairs))
    print('total', round(old, 2), round(new, 2), 'reduction %', round(100*(1-new/old), 1))
    assert new < old*.80
