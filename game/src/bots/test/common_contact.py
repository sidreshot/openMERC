#!/usr/bin/python3
"""Compare common_arm_wound.py --damage right/left with contact off and on.
Move heretic to t15.9, keep arm_wound, series and g3_debug on. Use --door
for the stationary common_jamb_drive.py scene (g3_debug 1, godmode).
For --dodge LOG repeat the right-arm trial with a t14.9 command:
cmd omsetpos 202 -96 24 170 4 (out of reach but still inside 120).
For --orbit LOG instead set om_survival_common_nav 0 at t14.5 and
query it at t15.3, keeping heretic at t10.7.
"""
import argparse
import math
import re
from pathlib import Path


def contacts(path):
    text = path.read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search('ERROR:|SnapPosition|ALL SURVIVORS ARE DOWN', text):
        raise ValueError('incomplete scene')
    starts, origins, hits = {}, {}, {}
    for line in text.splitlines():
        wind = re.match(r'CI_WIND ent (\d+) target 1 t (\S+) anim (\S+) dist (\S+) speed (\S+)', line)
        if wind:
            starts[wind[1]] = (float(wind[2]), wind[3], float(wind[4]), float(wind[5]))
        shot = re.match(r'G3 hit 1\(player\) by (\d+) .* mod 31 pt \((.*?)\) .* org \((.*?)\)', line)
        if shot:
            # The strike starts at eye height. Compare horizontal origins only.
            a, b = [list(map(float, p.split()))[:2] for p in shot.group(2, 3)]
            origins[shot[1]] = math.dist(a, b)
        hit = re.match(r'CI_HIT ent (\d+) target 1 t (\S+) damage (\d+)', line)
        if hit:
            actor, t, damage = hit.groups()
            start, arm, distance, speed = starts.pop(actor)
            if abs(float(t) - start - .1) > .001:
                raise ValueError('wrong windup duration')
            hits.setdefault(actor, []).append((float(t), origins.pop(actor), int(damage), arm, distance, speed))
    return text, hits


def check(control, trial, door):
    before, old = contacts(control)
    after, new = contacts(trial)
    runner = '64' if door else '63'
    a, b = old[runner][0], new[runner][0]
    print(trial.parent.name, 'first (tick, gap, damage, clip, start gap, speed)', a, '->', b)
    if a[1] <= 64 or not 0 < b[0] - a[0] <= .31 or b[5] < 200:
        raise ValueError('expected a later contact while sprinting')
    if door:
        # A new arrival cries out on the exact impact tick of the second swipe.
        if ('CI_HEARD ent 63 caller 62 target 1 t 20.50 ' not in after or
                not any(h[0] == 20.5 for h in new.get('63', []))):
            raise ValueError('same-target shriek interrupted the second fighter')
    else:
        for marker in ('G3 zones', 'OMBULLET', 'CI_HURT', 'CI_HOLD ent 63'):
            baseline = re.findall('^' + marker + ' .*', before, re.M)
            if not baseline or baseline != re.findall('^' + marker + ' .*', after, re.M):
                raise ValueError(f'different {marker}')
        if a[3] != b[3] or a[2] != 30 or b[2] != 30:
            raise ValueError('switched hand or damage changed')
        if not {'61', '62', '63', '64'} <= new.keys():
            raise ValueError('missing close-range fighter')
    fighters = ('63', '64') if door else old
    if door:
        # The third arrival stays behind both shoulders. Its only legacy
        # hit from 74.7 units must disappear, without losing its pursuit.
        if (len(old.get('62', [])) != 1 or old['62'][0][1] <= 64 or '62' in new or
                'CI_FRAME ent 62 state chase t 27.70 ' not in after):
            raise ValueError('unexpected rear-rank contact or missing pursuit')
    for actor in fighters:
        times = [h[0] for h in new.get(actor, [])]
        if len(times) < len(old[actor]) - 1 or len(times) < 2:
            raise ValueError(f'lost attacker {actor}')
        if any(not .79 <= y-x <= .91 for x, y in zip(times, times[1:])):
            raise ValueError(f'broken cadence for {actor}')
    gaps = [h[1] for rows in new.values() for h in rows]
    print('hits', {a: len(h) for a, h in new.items()}, 'max XY', max(gaps))
    if max(gaps) > 48.02:
        raise ValueError('out-of-range hit')


def check_dodge(path):
    text, hits = contacts(path)
    miss = re.search(r'CI_MISS ent 63 target 1 t 16\.20 dist (\S+)', text)
    if ('CI_WIND ent 63 target 1 t 16.10 ' not in text or not miss or
            not 48 < float(miss[1]) < 120 or 'omsetpos 202.0 -96.0' not in text):
        raise ValueError('no dodge between windup and impact')
    t, gap, damage = hits['63'][0][:3]
    print('dodge', miss[1], 'next contact', t, gap, damage)
    if t != 17 or gap > 48.02 or damage != 30:
        raise ValueError('damage on dodge or no prompt follow-up')


def check_orbit(path):
    text, hits = contacts(path)
    if '"om_survival_common_nav" is "0"' not in text or 'godmode ON' not in text:
        raise ValueError('expected fallback movement scene')
    if not hits.get('63') or hits['63'][0][0] > 16.5 or hits['63'][0][1] > 48.02:
        raise ValueError('runner orbited before reaching the survivor')
    print('fallback first contact', hits['63'][0])


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('control', type=Path)
    p.add_argument('trial', type=Path)
    p.add_argument('--door', action='store_true')
    p.add_argument('--dodge', type=Path)
    p.add_argument('--orbit', type=Path)
    args = p.parse_args()
    check(args.control, args.trial, args.door)
    if args.dodge:
        check_dodge(args.dodge)
    if args.orbit:
        check_orbit(args.orbit)
