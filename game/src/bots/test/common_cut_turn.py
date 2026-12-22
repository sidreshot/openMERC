#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""nycctf1 courtyard, common_push_off setup with vid_maxfps 30.

Schedule the northward break at t15.55 (after CI_FEET 16.90, not 17.00),
with om_survival_common_cut_turn 1. Runner 64 slides against the wall before
turning west. Measure lateral heel travel during left support, not toe lock.
"""
import argparse
import math
from pathlib import Path
import re


def check(path):
    text = path.read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search(r'ERROR:|SnapPosition|\bnan\b', text, re.I):
        raise ValueError('incomplete run')
    contacts = {}
    for line in text.splitlines():
        if not line.startswith('CI_FOOTXY ent 64 '):
            continue
        row = line.split()
        t, x, y, fx, fy, lx, ly, z = (float(row[i]) for i in (4, 6, 7, 9, 10, 12, 13, 14))
        if 17.09 <= t < 17.20 and 0 < z < 8:
            pose = x, y, fx, fy, lx, ly
            if contacts.setdefault(t, pose) != pose:
                raise ValueError('inconsistent passes')
    times = sorted(contacts)
    if len(times) < 2 or times[-1] - times[0] < .03:
        raise ValueError('insufficient planted samples')
    x, y, _, _, lx, ly = contacts[times[0]]
    X, Y, fx, fy, L, H = contacts[times[-1]]
    dt = times[-1] - times[0]
    dx, dy = X - x, Y - y
    if not 199 < x < 205 or abs(dx) > 1.5 or not 170 < dy / dt < 230:
        raise ValueError('not the northbound wall pass')
    slip = abs((L - lx) * dy - (H - ly) * dx) / math.hypot(dx, dy) / dt
    error = abs(math.degrees(math.atan2(fx * dy - fy * dx, fx * dx + fy * dy)))
    print(path.parent.name, times, 'lateral u/s', round(slip, 2), 'heading deg', round(error, 2))
    if not (slip < 100 and error < 25):
        raise ValueError('sideways running along wall')
    return re.findall(r'^CI_(?:POS|FRAME|HIT|WIND|MISS|STATE) .*', text, re.M)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', nargs='+', type=Path)
    logs = parser.parse_args().logs
    reference = check(logs[0])
    for path in logs[1:]:
        if check(path) != reference:
            raise ValueError('server movement or attacks changed')
