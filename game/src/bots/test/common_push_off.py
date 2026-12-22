#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check the missed claw -> sprint exit in the nycctf1 courtyard.

Use the common_strike_clock profile with three runners, om_botdebug 6,
fixedtime 100000, vid_maxfps 10. Start at 168 -96 40 270; heretic at 10.7,
omsetpos 168 -96 40 270 8 at 10.8, omsetpos 168 280 25 270 0 at 15.6.
Render t12.2-19.5. Compare against the next 300 ms cycle on level ground.
"""
import argparse
from pathlib import Path
import re


def check(path):
    text = path.read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search(r'ERROR:|SnapPosition|\bnan\b', text, re.I):
        raise ValueError('incomplete run')
    miss = re.search(r'^CI_MISS ent 62 target 1 t (\S+)', text, re.M)
    if not miss:
        raise ValueError('missing breakaway during attack')
    tick = round(float(miss[1])*10) + 1
    poses = {}
    for row in re.finditer(r'^CI_FERAL gait 3 phase (\S+).*\n(?:CI_ARM .*\n){2}'
                           r'CI_CONTACT gait 3 t (\S+) y (\S+) left \S+ (\S+) right \S+ (\S+)', text, re.M):
        phase, time, y, left, right = map(float, row.groups())
        key = round(time*10)
        if abs(key/10-time) > .001:
            continue
        entry = phase, y, left, right
        if poses.setdefault(key, entry) != entry:
            raise ValueError('different shadow and colour contacts')
    errors = []
    for step in range(3):
        a, b = poses[tick+step], poses[tick+step+3]
        if a[0] != b[0] or not 65 < b[1]-a[1] < 76:
            raise ValueError('need matched running cycles')
        print(path.parent.name, (tick+step)/10, 'phase', a[0], 'heel Z', a[2:], 'next', b[2:])
        errors.extend(abs(x-y) for x, y in zip(a[2:], b[2:]))
    print('max heel height difference', round(max(errors), 3))
    if max(errors) > .5:
        raise ValueError('strike pose still carried into first running cycle')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    check(parser.parse_args().log)
