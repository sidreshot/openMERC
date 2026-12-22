#!/usr/bin/python3
"""After common_corpse.py's four-bot clear on dm/nycctf1 keep heretic.
Set om_shotdebug 1 and g3_debug 1. At t21 cmd omsetpos 110 56 40 270 29,
t22 +attack, t23.3 -attack, t24 +forward, t24.75 -forward, quit t28.
Set om_entdump 1 every 100 ms from t21 to t26.9 with refresh on.
Compare om_survival_common_corpse_hits 0 and 1 at the same fixedtime.
"""
import re
import sys
from pathlib import Path


def check(path, enabled):
    text = Path(path).read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search('ERROR:|SnapPosition|Segmentation fault', text):
        raise ValueError(f'{path}: incomplete run or engine error')
    slots = re.findall(r'Zombie Survive: corpse slot (\d+)', text)
    if len(slots) != 4 or len(set(slots)) != 4:
        raise ValueError(f'unexpected handoffs: {slots}')
    samples = []
    for frame in text.split('om_entdump: real ')[1:]:
        poses = dict(re.findall(r'  ent (\d+) (org\([^)]+\) ang\([^)]+\) frame \d+) flags', frame))
        samples.append((tuple(poses[s] for s in slots), float(poses['1'].split()[1])))
    if len(samples) < 50 or len({p for p, y in samples}) != 1:
        raise ValueError('missing samples, corpse moved or changed pose')
    ys = [y for p, y in samples]
    if max(ys) < 50 or min(ys) > -130 or not any(-111 < y < -25 for y in ys):
        raise ValueError('player did not cross the bodies')
    hits = re.findall(r'OMBULLET bodyque .* take 0 hp 0->0 mesh (\d)', text)
    wounds = re.findall(r'G3 zones [0-9]+.* ghoul hits [1-9]', text.split('omsetpos 110.')[-1])
    print(Path(path).parent.name, 'samples', len(ys), 'player y', max(ys), min(ys),
          'bodies', len(slots), 'hits', len(hits), 'wounds', len(wounds))
    if len(hits) < 3 or set(hits) != {str(int(enabled))} or len(wounds) != (len(hits) if enabled else 0):
        raise ValueError('wrong number of posed hits or wound events')


if __name__ == '__main__':
    before, after = sys.argv[1:]
    check(before, False)
    check(after, True)
