#!/usr/bin/python3
"""Check the full wrist swing on the common_run_clock.py side view.

Use a single dense log, or three runs with om_survival_common_sprint_phase
0.40, 0.34 and 0.28 on the SAME renderer/preset. At 10 Hz a 300 ms cycle
only shows three phases per run. Never stitch the timelines together.
For delayed entry render from t10.9, set r_norefresh 1 at t11.4 and
restore 0 at t12.4. Keep ghl_blend at its normal 0.18 seconds.
"""
import argparse
from collections import defaultdict
from math import isfinite
from pathlib import Path
import re

from common_feral import check_arms
from common_run_clock import check


def profile(text):
    result = []
    for pattern in (r'^GL_VERSION: (.+)', r'^r_om_preset (\d+) applied',
                    r'^CI_POS .*', r'^CI_HEARD .*', r'^CI_WIND .*', r'^CI_HIT .*'):
        lines = re.findall(pattern, text, re.M)
        if not lines:
            raise ValueError('missing ' + pattern)
        result.append(lines)
    return result


def sweep(paths):
    reference = None
    poses = defaultdict(dict)
    logs = []
    for path in paths:
        if not check(path):
            raise ValueError(f'{path}: invalid run clock')
        text = path.read_text(errors='replace')
        current = profile(text)
        if reference is not None and current != reference:
            raise ValueError(f'{path}: renderer, preset, movement or combat changed')
        reference = current
        if set(re.findall(r'^CI_RUNCLOCK gait (\d+)', text, re.M)) != {'1', '2', '3'} or \
                "couldn't play animation" in text:
            raise ValueError(f'{path}: missing sprint clock or failed clip')
        # Older captures have no Play timestamp; the repeated-phase check
        # below still detects a delayed blend on those clients.
        clocks = re.findall(r'^CI_RUNCLOCK gait (\d+) raw \S+ pose (\S+) blend (\S+) '
                            r'last \S+ play (\S+)', text, re.M)
        for gait, pose, blend, play in clocks:
            t, start, switch = map(float, (pose, blend, play))
            if not all(map(isfinite, (t, start, switch))) or \
                    (start != -1 and not 0 <= start <= min(t, switch)):
                raise ValueError(f'{path}: gait {gait} late blend {start} at {t}, play {switch}')
        logs.append(text)
        rows = re.findall(r'^CI_ARM gait (\d+) side (\d+) phase (\S+) lateral (\S+) '
                          r'drop (\S+) knee (\S+) reach (\S+)', text, re.M)
        if len(rows) != 2 * text.count('CI_CONTACT '):
            raise ValueError(f'{path}: incomplete arm diagnostics')
        for g, side, phase, lateral, drop, knee, reach in rows:
            p, x, z, k, y = map(float, (phase, lateral, drop, knee, reach))
            if not (0 <= p <= 1 and abs(x) < 0.42 and z > 0.40 and all(map(isfinite, (z, k, y)))):
                raise ValueError(f'{path}: invalid or flared arm at {phase}')
            p %= 1
            curve = poses[g, side]
            # Phases are rounded to 0.001, reach to 0.01 in CI_ARM.
            if p in curve and abs(curve[p] - y) > 0.25:
                raise ValueError(f'{g}/{side}: inconsistent reach at phase {p}')
            curve[p] = y
    check_arms('\n'.join(logs))
    for key, curve in sorted(poses.items()):
        # Sort only the phase portrait, after testing time order per run.
        phases = sorted(curve)
        gaps = [b-a for a, b in zip(phases, phases[1:] + [phases[0]+1])]
        ys = [curve[p] for p in phases]
        # One forward and one backward stroke give exactly twice the range.
        travel = sum(abs(y-x) for x, y in zip(ys, ys[1:] + ys[:1]))
        extra = travel - 2 * (max(ys) - min(ys))
        print(key, 'unique', len(phases), 'max phase gap', round(max(gaps), 3),
              'extra travel', round(max(0, extra), 3))
        if len(phases) < 8 or max(gaps) > 0.16 or extra > 1:
            raise ValueError(f'{key}: incomplete coverage or repeated wrist reversal')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', nargs='+', type=Path)
    sweep(parser.parse_args().logs)
