#!/usr/bin/python3
"""Natural contact in the starting room, dm/nycctf1. On a fresh server use
+set cheats 1 +set om_botdebug 4
+om_after t10.7 'cmd heretic' +om_after t50 quit +exec menus/om_survival_preview.cfg
Never reposition the survivor or force a target in this scenario.
"""
import math
import re
import sys
from pathlib import Path


def check(path):
    text = Path(path).read_text(errors='replace')
    live = text.partition('Zombie Survive: ZOMBIE WINS')[0]
    ids = set(re.findall(r'CI_POS ent (\d+) ', live))
    swings = set(re.findall(r'CI_HIT ent (\d+) target 1 ', live))
    upstairs = set()
    for ent in ids:
        points = [tuple(map(int, xyz.split())) for xyz in
                  re.findall(rf'CI_POS ent {ent} t [\d.]+ at \(([^)]+)\)', live)]
        if points[0][1] >= 0 or any(math.dist(a, b) > 165 for a, b in zip(points, points[1:])):
            continue
        if any(y > 1880 and z >= 134 for x, y, z in points):
            upstairs.add(ent)
    alert = re.search(r'CI_STATE ent (\d+) alert t ([\d.]+)', live)
    chase = alert and re.search(rf'CI_STATE ent ({alert[1]}) chase t ([\d.]+)', live)
    approach = alert and re.search(rf'CI_ROOM ent {alert[1]} ', live[:alert.start()])
    print(path, 'bots', sorted(ids), 'upstairs', sorted(upstairs), 'swung', sorted(swings),
          'alert', alert and alert.groups(), 'chase', chase and chase.groups())
    return (len(ids) == 3 and upstairs == ids and swings == ids and approach and chase and
            abs(float(chase[2]) - float(alert[2]) - 0.3) < 0.01 and
            'godmode ON' in live and 'ShutdownGame' in text and
            not re.search('omsetpos |SnapPosition|ERROR:|ZOMBIE WINS|Segmentation fault', text))


if __name__ == '__main__':
    sys.exit(len(sys.argv) < 2 or not all([check(path) for path in sys.argv[1:]]))
