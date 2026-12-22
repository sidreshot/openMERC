#!/usr/bin/python3
"""Counter a running swing, nycctf1, fresh common_floors.cfg without moves.
Use vid_maxfps 10, om_botdebug 8, g3_debug 1, common_series, contact,
mobile, alt_swipe, feet, feral, run_clock and claws 1, sprint 2. Remove
heretic, quit t18. Use om_after t11.7 "cmd omsetpos 168 -96 24 171 18"
to aim and om_after t13.7 "cmd omshove" on both (between WIND and HIT
#63); enable om_survival_common_shove only on the second run.
Repeat presses at t13.8, t14.5 and t15.2 must not interrupt the recovery.

For --defense OFF ON LATE use the defense profile without god mode,
om_after t22 "cmd omsetpos 0 2176 152 238 20" and cmd omshove at t27.0
(t27.1 for LATE). Stop after defeat. Adjust client delays to match WIND.
For --grip use the two ON logs above with om_survival_common_shove_grip 1.
"""
import math
import re
import sys
from pathlib import Path


def check(control, trial, late=None):
    for text in (control, trial, late) if late is not None else (control, trial):
        if 'ShutdownGame' not in text or re.search(r'ERROR:|SnapPosition|godmode ON|cratered', text):
            raise ValueError('invalid or protected run')
    swing = r'^CI_WIND ent (\d+) target 1 t (\S+) anim (\S+) dist (\S+)'
    before, after = re.search(swing, control, re.M), re.search(swing, trial, re.M)
    if not before or not after or before.groups() != after.groups():
        raise ValueError('different approaches')
    first = before.groups()
    actor, start, _, _ = first
    tick = round(float(start) * 10)
    def blows(text):
        return [(round(float(t)*10), int(d)) for t, d in re.findall(
            rf'^CI_HIT ent {actor} target 1 t (\S+) damage (\d+)', text, re.M)]
    old, new = blows(control), blows(trial)
    pushes = re.findall(r'^CI_SHOVE ent (\d+) by 1 t (\S+) interrupt (\d+)', trial, re.M)
    print('first swing', first, 'shoves', pushes, 'contacts', old, '->', new)
    if not old or old[0][0] != tick + 1 or not old[0][1] or 'CI_SHOVE ' in control:
        raise ValueError('expected unprotected control hit')
    if pushes != [(actor, f'{(tick + 1) / 10:.2f}', '1')]:
        return False
    if f'CI_FEET ent {actor} t {(tick+2)/10:.2f} anim std_sarmunhurt_lt_a_n ground 1 ' not in trial:
        return False
    if f'CI_STATE ent {actor} chase t {(tick+6)/10:.2f}\n' not in trial:
        return False
    if not new or not tick + 7 <= new[0][0] <= tick + 15 or new[0][1] != old[0][1]:
        return False
    points = {round(float(t)*10): tuple(map(int, xyz.split())) for t, xyz in re.findall(
        rf'^CI_POS ent {actor} t (\S+) at \(([^)]+)\)', trial, re.M)}
    path = [points[t] for t in range(tick+1, new[0][0]+1)]
    player = (0, 2176, 152) if late is not None else (168, -96, 24)
    gaps = [math.dist(p, player) for p in path]
    print('distance to player', [round(d, 1) for d in gaps])
    max_step = 50 if late is not None else 32
    if max(gaps) < gaps[0]+20 or gaps[-1] > 49 or any(
            math.dist(a, b) > max_step for a, b in zip(path, path[1:])):
        return False
    if late is not None:
        return (blows(late)[:1] == old[:1] and
                f'CI_SHOVE ent {actor} by 1 t {(tick+2)/10:.2f} interrupt 0 ' in late and
                all('Zombie Survive: ZOMBIE WINS' in text for text in (control, trial, late)))
    return re.search(rf'^CI_HIT ent (?!{actor} )\d+ target 1 t \S+ damage [1-9]', trial, re.M)


if __name__ == '__main__':
    if sys.argv[1:2] == ['--grip']:
        # Same grounded windup counter in the doorway and in the base room.
        # Measure displacement from impact, not range to two different starts.
        if len(sys.argv) != 4:
            sys.exit('common_shove.py --grip DOOR BASE')
        ok = True
        for name, player in zip(sys.argv[2:], [(168, -96, 24), (0, 2176, 152)]):
            log = Path(name).read_text(errors='replace')
            events = re.findall(r'^CI_SHOVE ent (\d+) by 1 t (\S+) interrupt 1 ', log, re.M)
            if len(events) != 1 or 'ShutdownGame' not in log or re.search('SnapPosition|ERROR:', log):
                sys.exit('invalid counter run: ' + name)
            actor, t = events[0]
            start = round(float(t) * 10)
            pos = {round(float(s)*10): tuple(map(int, xyz.split())) for s, xyz in re.findall(
                rf'^CI_POS ent {actor} t (\S+) at \(([^)]+)\)', log, re.M)}
            if not 30 <= math.dist(pos[start], player) <= 45:
                sys.exit('wrong contact location: ' + name)
            travel = [math.dist(pos[start], pos[start+i]) for i in range(1, 6)]
            print(name, 'travel', [round(d, 1) for d in travel])
            ok &= 17 <= travel[0] <= 21 and 26 <= max(travel) <= 32
        sys.exit(not ok)
    defense = sys.argv[1:2] == ['--defense']
    paths = sys.argv[2:] if defense else sys.argv[1:]
    if len(paths) != (3 if defense else 2):
        sys.exit('common_shove.py OFF ON | --defense OFF ON LATE')
    sys.exit(not check(*(Path(p).read_text(errors='replace') for p in paths)))
