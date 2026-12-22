#!/usr/bin/python3
"""Compare two stationary nycctf1 defense runs through survivor death (t39).
Set g3_debug 1, om_botdebug 6, g_om_spawntime 1 before the defense cfg.
Keep FPS and spawn timing identical. Toggle only om_survival_common_rake.
For --pack use the third wave in common_lane.py or the common_jamb_drive.py doorway.
"""
import argparse
import math
import re
from pathlib import Path


def duel(path):
    text = path.read_text(errors='replace')
    if 'ShutdownGame' not in text or 'ZOMBIE WINS' not in text or 'SnapPosition' in text:
        raise ValueError(f'{path}: incomplete defense')
    hits = re.findall(r'^CI_HIT ent (\d+) target 1 t (\S+) damage (\d+)', text, re.M)
    winds = re.findall(r'^CI_WIND ent (\d+) target 1 t (\S+) anim (\S+) dist \S+ speed (\S+)', text, re.M)
    shots = re.findall(r'^G3 hit 1\(player\) by (\d+) .* mod 31 pt \((.*?)\) .* org \((.*?)\)', text, re.M)
    if not len(hits) == len(winds) == len(shots) == 5 or float(winds[0][3]) < 200:
        raise ValueError(f'{path}: need a running entry and five clean swings')
    positions = []
    for i, ((actor, t, dmg), (runner, start, arm, _), (source, pt, org)) in enumerate(zip(hits, winds, shots)):
        if not actor == runner == source == hits[0][0] or pt != shots[0][1] or int(dmg) <= 0:
            raise ValueError('expected one fighter and a stationary victim')
        if abs(float(t) - float(start) - .1) > .001 or (i and arm == winds[i-1][2]):
            raise ValueError('wrong windup or repeated hand')
        x, y, _ = map(float, pt.split())
        a, b, _ = map(float, org.split())
        if math.hypot(a-x, b-y) > 48.02:
            raise ValueError('out of reach')
        positions.append((a-x, b-y))
    return hits, [w[2] for w in winds], positions, text.count('CI_RAKE ent ')


def check(before, after):
    old, new = duel(before), duel(after)
    if old[:2] != new[:2] or old[2][0] != new[2][0] or old[3]:
        raise ValueError('different entry, timing, damage or hands')
    base, step = old[2][1], new[2][1]
    axis = 0 if abs(base[0]) < abs(base[1]) else 1
    gain = abs(step[axis]) - abs(base[axis])
    print(after.parent.name, 'hits', new[0], 'shoulder', base, '->', step, 'gain', round(gain, 2))
    if not 8 <= gain <= 24 or abs(step[1-axis] - base[1-axis]) > 1 or new[3] != 1:
        raise ValueError('missing or excessive shoulder drive')
    if any(math.dist(step, pos) > 1 for pos in new[2][2:]):
        raise ValueError('continued orbit after the step')


def pack(path):
    text = path.read_text(errors='replace')
    events = re.findall(r'^CI_(?:POS|STATE|HIT|MISS|SHOULDER|WIND) .*', text, re.M)
    if 'ShutdownGame' not in text or len(set(re.findall(r'^CI_HIT ent (\d+)', text, re.M))) < 2:
        raise ValueError('incomplete pack run')
    if 'CI_RAKE ent ' in text:
        raise ValueError('solo step in a closing pack')
    return events


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--pack', action='store_true')
    parser.add_argument('control', type=Path)
    parser.add_argument('trial', type=Path)
    args = parser.parse_args()
    if args.pack:
        events = pack(args.control)
        if pack(args.trial) != events:
            raise ValueError('changed pack movement or combat')
        print(args.trial.parent.name, len(events), 'matching pack events')
    else:
        check(args.control, args.trial)
