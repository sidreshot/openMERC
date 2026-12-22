#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare two nycctf1 menu captures with om_botdebug 6, cheats 1,
om_survival_test_player_spot "114 584 69 -95", godmode t10.7, quit t21.
Pass om_survival_common_sprint 0 first, then 2 (set before map in preset).
Check alternating heel lifts on the actual bodies, not just ZANIM requests.
For --independent compare sprint 2 with sprint_phase 0 vs a nonzero fraction, same scene.
"""
import argparse
import re
from itertools import combinations
from pathlib import Path
from statistics import median


def slide(text):
    # Straight, flat northbound segment. Measure travel in world Y over
    # 100 ms only for heels low at BOTH endpoints, not the swinging foot.
    previous, distances = {}, []
    for ent, time, y, left, lh, right, rh in re.findall(
            r'CI_STRIDE ent (\d+) t (\S+) speed \d+ y (\S+) left (\S+) (\S+) right (\S+) (\S+)', text):
        t, y, left, lh, right, rh = map(float, (time, y, left, lh, right, rh))
        if not (13.8 <= t <= 16 and -240 < y < 265):
            continue
        feet = ((left, lh), (right, rh))
        if ent in previous:
            start, origin, old = previous[ent]
            if abs(t - start - .1) < .001 and 24 < y - origin < 27:
                distances.extend(abs(a-b) for (a, h), (b, k) in zip(feet, old) if max(h, k) < 7)
        previous[ent] = t, y, feet
    if len(distances) < 10:
        raise ValueError('insufficient low heel samples')
    print('low heel travel', round(median(distances), 2), 'samples', len(distances))
    return median(distances)


def lockstep(text):
    frames, streaks = {}, {}
    for ent, time, left, right in re.findall(
            r'CI_FEET ent (\d+) t (\S+) anim cch_r_n_pk_n ground 1 .*? heels (\S+) (\S+)', text):
        frames.setdefault(round(float(time) * 10), {})[ent] = float(left), float(right)
    longest = 0
    if sum(len(frame) == 3 for frame in frames.values()) < 10:
        raise ValueError('not enough simultaneous strides')
    for tick, frame in sorted(frames.items()):
        for a, b in combinations(sorted(frame), 2):
            if max(abs(x-y) for x, y in zip(frame[a], frame[b])) <= .15:
                prev, n = streaks.get((a, b), (-1, 0))
                n = n + 1 if tick == prev + 1 else 1
                streaks[a, b] = tick, n
                longest = max(longest, n)
    return longest


def check(control, test, independent=False):
    for text in (control, test):
        if 'ShutdownGame' not in text or re.search(r'ERROR:|couldn.t play animation', text):
            raise ValueError('incomplete capture or animation failure')
    for key in ('HOLD', 'HEARD', 'FRAME', 'WIND', 'HIT'):
        events = re.findall('CI_' + key + ' .*', test)
        if not events or events != re.findall('CI_' + key + ' .*', control):
            raise ValueError(key + ' changed or missing')
    if 'std_trun_n_a_n' in test:
        raise ValueError('one-shot gesture still selected')
    pursuit = test.partition('CI_HEARD ')[2]
    if re.search(r'CI_FEET .* anim std_ashuffle_n_p_a ', pursuit):
        raise ValueError('stationary aiming gesture during pursuit')
    runners = {}
    for ent, time, clip, left, right in re.findall(
            r'CI_FEET ent (\d+) t (\S+) anim (\S+) ground 1 .*? heels (\S+) (\S+)', pursuit):
        if clip not in ('std_r_n_pk_n', 'cch_r_n_pk_n'):
            continue
        tick = round(float(time) * 10)
        diff = float(left) - float(right)
        if abs(diff) > 3:
            runners.setdefault(ent, []).append((tick, diff > 0))
    if len(runners) != 3:
        raise ValueError('missing runners')
    for ent, samples in runners.items():
        swaps = sum(a != b and 0 < u-t <= 5 for (t, a), (u, b) in zip(samples, samples[1:]))
        print(ent, 'heel swaps', swaps)
        if swaps < 3:
            raise ValueError('no sustained stride on ' + ent)
    if independent:
        calm = [re.findall(r'CI_FEET .*', s.partition('CI_HEARD ')[0]) for s in (control, test)]
        if not calm[0] or calm[0] != calm[1]:
            raise ValueError('changed poses before alarm')
        old, new = lockstep(control), lockstep(test)
        print('longest lockstep (ticks)', old, '->', new)
        if old <= 2 or new > 2:
            raise ValueError('missing control or sustained synchronized strides')
        if slide(test) > slide(control):
            raise ValueError('increased low heel travel')
    elif 'CI_STRIDE ' in control and slide(test) >= slide(control):
        raise ValueError('no reduction in sliding')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--independent', action='store_true')
    parser.add_argument('logs', nargs=2, type=Path)
    args = parser.parse_args()
    check(*(p.read_text(errors='replace') for p in args.logs), independent=args.independent)
