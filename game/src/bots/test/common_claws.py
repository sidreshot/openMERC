#!/usr/bin/python3
"""Rendered claw contacts on the common_jamb_drive.py stationary target.
Enable feral, gaze, run_clock, botdebug 6, render through t23.5 from
om_fxview "108 620 101 14 270 0 0". Pass control and trial logs in that
order, toggling only om_survival_common_claws (0 then 1) at equal fixedtime.
"""
import re
import sys
from pathlib import Path


def check(control, trial):
    def track(s):
        return re.findall(r'^CI_(?:STATE|POS|STRIDE|HIT|MISS|WIND|HOLD) .*', s, re.M)

    ok = track(control) == track(trial) and 'ShutdownGame' in trial and 'SnapPosition' not in trial
    hits = {(ent, round(float(t)*10)) for ent, t in re.findall(r'CI_HIT ent (\d+) target 1 t (\S+)', trial)}
    samples = {}
    for ent, clip, play, age, left, right in re.findall(
            r'CI_CLAW ent (\d+) clip (\S+) play (\S+) age (\S+) phase \S+ reach (\S+) (\S+)', trial):
        samples.setdefault((ent, round(float(play)*10), clip.lower()), []).append(
            (float(age), float(left), float(right)))
    sides = {}
    recovered = moving = 0
    for ent, time, clip, speed in re.findall(r'CI_WIND ent (\d+) target 1 t (\S+) anim (\S+) dist \S+ speed (\S+)', trial):
        tick = round(float(time)*10)
        if (ent, tick+1) not in hits or clip not in ('std_mslash_n_kp_n', 'std_tknife_n_k_a'):
            continue
        poses = samples.get((ent, tick, clip), [])
        if not poses:
            continue
        hand = 1 if clip.startswith('std_tknife') else 2
        contact = [p for p in poses if 0.06 <= p[0] <= 0.14]
        if not contact:
            print('missing contact', ent, time, min(poses))
            ok = False
            continue
        peak = min(contact, key=lambda p: abs(p[0] - 0.1))
        print(ent, time, 'age/L/R', peak)
        ok &= peak[hand] >= 18 and peak[hand] - peak[3-hand] >= 12
        sides.setdefault(ent, set()).add(hand)
        moving += float(speed) > 150
        rest = [p for p in poses if p[0] >= 0.4]
        if rest:
            ok &= all(max(p[1:]) < 13 for p in rest)
            recovered += 1
    print('track', len(track(trial)), 'sides', sides, 'running', moving, 'recovered', recovered)
    return ok and moving and recovered and sum(len(x) == 2 for x in sides.values()) >= 2


if __name__ == '__main__':
    raise SystemExit(not check(*(Path(p).read_text(errors='replace') for p in sys.argv[1:])))
