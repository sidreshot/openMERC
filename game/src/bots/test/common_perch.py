#!/usr/bin/python3
"""Preview nycctf1, om_botdebug 8, cheats 1, g_om_spawntime 1.
Start at 168 -96 40 yaw 180; heretic t10.7, omsetpos there t10.8.
Phantom t15.3, omsetpos 168 -96 120 270 57 t15.6, phantom t26.2,
omsetpos 168 220 25 270 0 t26.3, quit t34. Check real stairs separately.
"""
import argparse
import math
from pathlib import Path
import re


def check(path):
    text = path.read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search('ERROR:|SnapPosition|overflow', text):
        raise ValueError('incomplete preview')
    for ent in (63, 62, 64):
        coords = re.findall(rf'^CI_POS ent {ent} t 2[0-5]\.\d+ at \((.*?)\)', text, re.M)
        points = [tuple(map(int, c.split())) for c in coords]
        # A late arrival can still be running at 254 u/s at t19.90. Allow
        # one hold to brake, but no repeated moves during the next holds.
        moves = [math.dist(a, b) for a, b in zip(points, points[1:])]
        travel = sum(moves[3:])
        retries = re.findall(rf'^CI_NAV ent {ent} t 2[0-5]\.\d+ .* goal \(168 -96 120\) .* path 0 ', text, re.M)
        hits = re.findall(rf'^CI_HIT ent {ent} target 1 t (3\d\.\d+|29\.\d+)', text, re.M)
        print(path.parent.name, ent, 'total', round(sum(moves), 1), 'after settling', round(travel, 1),
              'retries', len(retries), 'contact', hits[:1])
        if len(points) != 60 or travel > 8 or len(retries) < 5 or not hits:
            raise ValueError('unsteady wait, no retries or failed pursuit on return')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', nargs='+', type=Path)
    for log in parser.parse_args().logs:
        check(log)
