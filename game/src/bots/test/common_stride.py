#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""common_preview.py --breakaway fixture, plus om_survival_common_hold_pose 1
and om_survival_common_run_phase 1. Compare against the same fixture with
both switches off. Set om_survival_common_sprint 0 in both presets: this
fixture tests legacy trun phase offsets. CI_FEET precedes Bot_Think.
"""
import re
import sys
from itertools import combinations
from pathlib import Path


def check(control, test):
    old, new = (Path(p).read_text(errors='replace') for p in (control, test))
    for s in (old, new):
        if 'ShutdownGame' not in s or re.search(r'ERROR:|SnapPosition|couldn.t play animation', s):
            raise ValueError('broken run')
    for key in ('HOLD', 'HEARD', 'WIND', 'HIT', 'POS', 'FRAME'):
        events = re.findall('CI_' + key + ' .*', new)
        if not events or events != re.findall('CI_' + key + ' .*', old):
            raise ValueError(f'{key} mismatch')
    poses = {}
    for ent, t, clip, ground, bolt, l, r in re.findall(
            r'CI_FEET ent (\d+) t (\S+) anim (\S+) ground (\d) floor \S+ lift \S+ bolt (\S+) heels (\S+) (\S+)', new):
        tick = round(float(t) * 10)
        pair = float(l), float(r)
        if ground == '1' and not (abs(float(bolt)) <= .5 and min(pair) >= 0):
            raise ValueError(f'foot contact {ent} {t}')
        poses.setdefault(tick, {})[ent] = clip, pair
    hold = re.findall(r'CI_HOLD ent (\d+) t (\S+)', new)
    caller = hold[0][0]
    ticks = [round(float(t) * 10) for _, t in hold]
    if ticks != list(range(ticks[0], ticks[0] + 4)) or any(e != caller for e, _ in hold):
        raise ValueError('missing alert')
    freeze = [poses[t][caller][1] for t in ticks]
    drift = max(max(z) - min(z) for z in zip(*freeze))
    launch = [poses[t][caller][1] for t in range(ticks[-1] + 1, ticks[-1] + 5)]
    if len(set(launch)) < 3:
        raise ValueError('pose still locked after cry')
    lengths = {}
    longest = samples = 0
    for tick, frame in sorted(poses.items()):
        if tick < 180:
            continue
        runners = {e: pair for e, (clip, pair) in frame.items() if clip == 'std_trun_n_a_n'}
        samples += len(runners) == 3
        for a, b in combinations(sorted(runners), 2):
            if max(abs(x-y) for x, y in zip(runners[a], runners[b])) <= .15:
                prev, n = lengths.get((a, b), (-1, 0))
                n = n + 1 if prev == tick - 1 else 1
                lengths[a, b] = tick, n
                longest = max(longest, n)
    print(test, 'alert drift', round(drift, 3), 'trio samples', samples, 'longest lockstep', longest)
    if samples < 20 or drift > .1 or longest > 2:
        raise ValueError('no sustained pursuit, moving alert or synchronized runners')


if __name__ == '__main__':
    check(*sys.argv[1:])
