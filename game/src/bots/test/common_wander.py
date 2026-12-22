#!/usr/bin/python3
"""nycctf1 preview, om_botdebug 6, cheats 1, om_survival_common_wander 1.
Protect the survivor (cmd heretic at t10.7). At t22 use +attack until t22.3
or (--sight) cmd omsetpos 24 -544 25 0 0. For the landing on a survivor
use 168 -320 40 270 0 with common_dismount 1. Quit at t55. No forced prey.
"""
import argparse
from collections import defaultdict
import math
from pathlib import Path
import re


def check(path, sight):
    text = path.read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search('ERROR:|SnapPosition|ZOMBIE WINS|too many pending', text):
        raise ValueError('invalid game run')
    positions = {(e, t): (int(x), int(y)) for e, t, x, y in re.findall(
        r'CI_POS ent (\d+) t (\S+) at \(\s*(-?\d+)\s+(-?\d+) ', text)}
    frames = defaultdict(list)
    for e, state, t, speed, target in re.findall(
            r'CI_FRAME ent (\d+) state (\w+) t (\S+) dist \S+ speed (\S+) fwd -?\d+ target (\d+)', text):
        frames[e].append((float(t), state, float(speed), target, positions[e, t]))
    if len(frames) != 3:
        raise ValueError('need three infected')
    starts = set()
    for e, track in frames.items():
        idle = [row for row in track if row[0] < 22]
        if len(idle) < 35 or any(s != 'idle' or target != '0' for _, s, _, target, _ in idle):
            raise ValueError('early target or missing idle')
        phases = ''.join('W' if v > 50 else 'P' if v < 1 else '' for _, _, v, _, _ in idle)
        peak = max(row[2] for row in idle)
        travel = sum(math.dist(a[4], b[4]) for a, b in zip(idle, idle[1:]))
        print(path.parent.name, e, phases, 'peak', peak, 'travel', round(travel))
        if peak > 110 or travel < 100 or not re.search('WW.*PP.*WW', phases):
            raise ValueError('expected slow walking, a full stop and another walk')
        starts.add(next(t for t, _, speed, _, _ in idle if speed > 50))
    if len(starts) == 1:
        raise ValueError('all idle walkers started together')
    heard = re.findall(r'CI_NOISE ent (\d+) kind 1 target 1 t (\S+)', text)
    charge = re.search(r'CI_STATE ent (\d+) chase t (\S+)', text)
    if not charge:
        raise ValueError('no chase')
    caller, end = charge.groups()
    if sight:
        if heard or not re.search(r'^omsetpos (24\.0 -544\.0|168\.0 -320\.0) ', text, re.M):
            raise ValueError('not a sight run')
        alert = re.search(rf'CI_STATE ent {caller} alert t (\S+)', text)
        if not alert:
            raise ValueError('no sight alert')
        start = alert[1]
    else:
        if {e for e, t in heard} != set(frames) or len({t for e, t in heard}) != 1:
            raise ValueError('not a shared shot')
        start = heard[0][1]
    listeners = {e for e, t in re.findall(rf'CI_HEARD ent (\d+) caller {caller} target 1 t (\S+)', text) if t == end}
    print('alert', caller, start, 'chase', end, 'listeners', sorted(listeners))
    if float(start) < 22 or abs(float(end) - float(start) - 0.3) > 0.001 or listeners != set(frames) - {caller}:
        raise ValueError('incorrect freeze or group call')
    for e in [caller] if sight else frames:
        holds = re.findall(rf'CI_HOLD ent {e} t (\S+) at (\([^)]+\)) speed (\S+)', text)
        ticks = [round(10 * (float(t) - float(start))) for t, _, _ in holds]
        if (ticks != list(range(4 if e == caller else 3)) or
                len({pos for _, pos, _ in holds}) != 1 or any(float(v) for _, _, v in holds)):
            raise ValueError('slid during freeze')
    for e, track in frames.items():
        chase = [row for row in track if row[0] > float(end)]
        if not chase or any(row[3] != '1' or row[1] not in ('chase', 'attack') for row in chase):
            raise ValueError(f'{e} lost target')
        burst, _, speed, _, _ = chase[0]
        print('sprint', e, burst, speed)
        if speed < 220 or burst - float(end) > 0.31:
            raise ValueError(f'{e} no opening sprint')
    hits = set(re.findall(r'CI_HIT ent (\d+) target 1 ', text))
    if hits != set(frames):
        raise ValueError(f'no melee contact: {set(frames) - hits}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sight', action='store_true')
    parser.add_argument('logs', type=Path, nargs='+')
    args = parser.parse_args()
    for log in args.logs:
        check(log, args.sight)
