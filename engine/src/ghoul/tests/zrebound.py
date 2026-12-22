#!/usr/bin/python3
"""Compare zrebound off/on logs from nycctf1 Preview, cap 10, om_botdebug 7.

Use zair, zmotion, zrush, run_clock, upright, arm_drive, player 114 584 69 -95 8,
om_fxview "191 421 66 5 180 0 0". Capture the third runner from t23 through t24.2.
"""
import sys
from zrush import read


def check(old, new):
    a, before, low = read(old)
    b, after, high = read(new)
    for prefix in ('CI_POS ', 'CI_FEET ', 'CI_HIT ', 'CI_WIND ', 'CI_ZLEG ', 'CI_ZAIR ', 'CI_FOOTXY '):
        rows = [s for s in a if s.startswith(prefix)]
        assert rows and rows == [s for s in b if s.startswith(prefix)], prefix
    assert before.keys() == after.keys() and low.keys() == high.keys()
    weights = {}
    for s in a:
        if s.startswith('CI_ZAIR '):
            v = s.split()
            weights[v[1], v[2]] = float(v[4]), float(v[6])
    for k in before:
        assert before[k][2:] == after[k][2:]
        if k[3] != 'run' or not 0 < sum(weights.get(k[:2], ())) < 1:
            assert before[k] == after[k], k
            for hand in '01':
                assert low.get((k, hand)) == high.get((k, hand)), k
    for hand in '01':
        steps = sorted((k for k in high if k[0][2] == '3' and k[1] == hand),
                       key=lambda k: float(k[0][1]))
        seams = 0
        for last, now in zip(steps, steps[1:]):
            if not 0 < weights.get(last[0][:2], (0, 0))[1] < .1 or now[0][:2] in weights:
                continue
            assert last[0][0] == now[0][0] and 0 < float(now[0][1]) - float(last[0][1]) < .101
            old_bend, bend = [abs(d[last][0] - d[now][0]) for d in (low, high)]
            print(last[0][:2], hand, 'elbow delta', old_bend, '->', bend,
                  'wrist drop', low[last][1], '->', high[last][1])
            assert bend < 30 and bend < old_bend / 2 and high[last][1] < low[last][1] - 3
            seams += 1
        assert seams, 'missing landing'


if __name__ == '__main__':
    check(*sys.argv[1:])
