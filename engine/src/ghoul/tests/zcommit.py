#!/usr/bin/python3
"""Compare ZCommit off/on with coil, claws, zmotion, zcombo, om_botdebug 7.

Use nycctf1 Preview, player 114 584 69 -95 8, om_fxview 108 636 96 12 270 0 0,
heretic, cap 10. Record t16.8–23.7. Compare poses by actor, hand, Play and age.
"""
import math
import sys
from pathlib import Path


def read(path):
    lines = Path(path).read_text(errors='replace').splitlines()
    assert any('ShutdownGame' in l for l in lines)
    samples = {}
    pending = None
    for line in lines:
        if line.startswith('CI_COIL '):
            assert pending is None
            pending = line.split()
        elif line.startswith('CI_COMBO '):
            v = line.split()
            assert pending and pending[2] == v[1] and pending[4] == 'LR'[int(v[2])]
            assert abs(float(pending[6]) - float(v[4])) < .001
            assert abs(float(pending[8]) - float(v[5])) < .001
            pos = tuple(map(float, pending[10:13]))
            assert all(map(math.isfinite, pos)) and float(pending[14]) == 0
            assert samples.setdefault(tuple(v[1:6]), pos) == pos
            if float(v[5]) >= .24 or float(v[5]) <= 0:
                assert math.hypot(*pos) == 0, line
            pending = None
    assert pending is None and samples
    return lines, samples


def check(old, new):
    a, before = read(old)
    b, after = read(new)
    for prefix in ('CI_POS ', 'CI_FEET ', 'CI_WIND ', 'CI_HIT ', 'CI_COMBO ', 'CI_ZFREE ', 'CI_FOOTXY '):
        rows = [s for s in a if s.startswith(prefix)]
        assert rows and rows == [s for s in b if s.startswith(prefix)], prefix
    assert before.keys() == after.keys()
    phases = {}
    offsets = {}
    for key, pose in after.items():
        actor, hand, style, play, age = key
        seen = phases.setdefault(key[:4], set())
        base = before[key]
        assert pose[1] == base[1], key
        delta = math.dist(pose, base)
        assert delta < 4.5
        if .085 <= float(age) <= .115:
            assert delta > .8, key
            seen.add('contact')
            if .091 <= float(age) <= .093:
                offsets[style] = (round((pose[0] - base[0]) * (1 - 2 * int(hand)), 1),
                                  round(pose[2] - base[2], 1))
        if .16 <= float(age) <= .20:
            assert delta > .5, key
            seen.add('follow')
        if float(age) >= .24:
            seen.add('released')
    complete = {int(k[2]) for k, p in phases.items() if len(p) == 3}
    print(new, len(after), 'samples', len({k[:4] for k in after}), 'swings',
          'actors', sorted({k[0] for k in after}), 'complete styles', sorted(complete))
    assert complete == set(range(5)) and len(set(offsets.values())) == 5, (phases, offsets)


if __name__ == '__main__':
    check(*sys.argv[1:])
