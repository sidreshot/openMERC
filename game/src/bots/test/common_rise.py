#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run common_preview.py --breakaway --vocals through t26 on dm/nycctf1.
Compare om_survival_common_rise_run 0 vs 1 with the same survivor move.
With sprint 2 move at t15.4 or t16.0 instead of t15.6: the faster loop
can clear both transitions between two CI_FRAME samples at t15.6.
CI_FRAME precedes selection; the next CI_FEET observes the selected clip.
"""
import re
import sys
from pathlib import Path


def load(path):
    s = Path(path).read_text(errors='replace')
    if 'ShutdownGame' not in s or re.search(r'ERROR:|SnapPosition|couldn.t play animation', s):
        raise ValueError('incomplete run')
    poses = {(e, round(float(t)*10)): (a, int(g), float(b), float(l), float(r))
             for e, t, a, g, b, l, r in re.findall(
                 r'CI_FEET ent (\d+) t (\S+) anim (\S+) ground (\d) floor \S+ lift \S+ bolt (\S+) heels (\S+) (\S+)', s)}
    return s, poses


def check(control, test):
    old, before = load(control)
    new, after = load(test)
    for key in ('HOLD', 'HEARD', 'WIND', 'HIT', 'POS', 'FRAME'):
        rows = re.findall('CI_' + key + ' .*', old)
        if not rows or rows != re.findall('CI_' + key + ' .*', new):
            raise ValueError(key + ' changed')
    down = [k for k, p in before.items() if p[0] == 'std_xcrouch_dwn_pk_a']
    running = [(e, round(float(t)*10)+1) for e, t, d, v in re.findall(
        r'CI_FRAME ent (\d+) state chase t (\S+) dist (\S+) speed (\S+)', old)
               if float(v) > 180 and float(d) > 200]
    if any(k not in before or k not in after for k in running):
        raise ValueError('missing next pose; capture through the end of the sprint')
    rising = [k for k in running if before[k][0] == 'cch_xcrouch_up_pk_a']
    if len({e for e, t in rising}) < 2:
        raise ValueError('not enough runners leaving crouch')
    for e in {e for e, t in rising}:
        first = min((k for k in down if k[0] == e), default=None)
        if first not in after or after[first][0] != 'std_xcrouch_dwn_pk_a':
            raise ValueError(f'missing duck under obstacle: {e}')
    for k in running:
        a, grounded, bolt, left, right = after[k]
        if grounded and not (abs(bolt) <= .5 and min(left, right) >= 0):
            raise ValueError(f'lost floor contact {k}')
    bad = [(k, after[k][0]) for k in running if after[k][0] == 'cch_xcrouch_up_pk_a'
           or (k in rising and after[k][0] != 'cch_r_n_pk_n')]
    print(test, 'fast', len(running), 'standing slides before', len(rising), 'unresolved', bad)
    if bad:
        raise ValueError('stationary posture during sprint')


if __name__ == '__main__':
    check(*sys.argv[1:])
