#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""nycctf1: common_cut_turn setup, push_off + pivot enabled, vid_maxfps 30.

Check runner 62 after a hit when the player crosses behind it at t15.55.
Keep the first right support and check the end of the 100 ms turn as well.
"""
import argparse
import math
from pathlib import Path
import re


def check(path):
    text = path.read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search(r'ERROR:|SnapPosition|\bnan\b', text, re.I):
        raise ValueError('incomplete run')
    if not all(line in text for line in ('CI_HIT ent 62 target 1 t 16.10',
                                         'CI_STATE ent 62 chase t 16.80',
                                         'CI_POS ent 62 t 17.20 at (169 31 24)')):
        raise ValueError('not the northbound break after a hit')
    poses = {}
    eye = None
    for line in text.splitlines():
        if line.startswith('CI_GAZE ent '):
            eye = float(line.split()[-1]) if line.startswith('CI_GAZE ent 62 target 1 ') else None
        if not line.startswith('CI_FOOTXY ent 62 '):
            continue
        row = line.split()
        t, fx, fy, x, y, z = (float(row[i]) for i in (4, 9, 10, 16, 17, 18))
        if 16.8 <= t <= 16.934:
            pose = abs(math.degrees(math.atan2(fx, fy))), eye, (x, y), z
            if eye is None or poses.setdefault(t, pose) != pose:
                raise ValueError('missing gaze or inconsistent passes')
        eye = None

    def sample(lo, hi):
        for t in sorted(poses):
            if lo <= t <= hi:
                return poses[t]
        raise ValueError(f'missing sample {lo}-{hi}: {sorted(poses)}')

    start = sample(16.8, 16.81)
    early = sample(16.83, 16.85)
    late = sample(16.865, 16.89)
    end = sample(16.9, 16.934)
    slip = math.dist(start[2], early[2])
    print(path.parent.name, [(t, round(p[0], 2), p[1]) for t, p in sorted(poses.items())],
          'right heel XY', round(slip, 2))
    if not (start[0] > 125 and early[0] < 65 and early[1] < 10 and late[0] < 12 and end[0] < 2):
        raise ValueError('facing away during pursuit')
    if not (0 < start[3] < 6 and 0 < early[3] < 7 and slip < 16):
        raise ValueError('right heel moved too far on push-off')
    return re.findall(r'^CI_(?:POS|HIT|WIND|MISS|STATE) .*', text, re.M)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', nargs='+', type=Path)
    logs = parser.parse_args().logs
    reference = check(logs[0])
    for path in logs[1:]:
        if check(path) != reference:
            raise ValueError('server movement or attacks changed')
