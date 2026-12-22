#!/usr/bin/python3
"""Paired nycctf1 preview tests with the low-arm wounded walk enabled.

Use common_wounded_pose.py's spot, aim yaw -100 pitch 13 (torso) or 15
(thigh), fire t15.29–15.55. Match the server's hit, not the input time.
Include the old and new torso logs, then old and new thigh logs.
"""
import argparse
from pathlib import Path
import re


def load(path, zone, hp):
    text = path.read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search(r'ERROR:|SnapPosition|couldn.t play animation|overflow', text):
        raise ValueError(f'{path}: incomplete or faulty scene')
    if (re.findall(r'^G3 zones (\d+) exit', text, re.M) != [str(zone)] or
            re.findall(r'^OMBULLET player .* hp 100->(\d+) mesh 1', text, re.M) != [str(hp)] or
            'G3 hit 64(player) by 1 ' not in text or text.count('OMBULLET ') != 1):
        raise ValueError(f'{path}: wrong shot')
    if re.search(r'^CI_FEET ent 64 .* anim std_(?:trun|ashuffle)', text, re.M):
        raise ValueError(f'{path}: legacy arm pose')
    return text


def check(before, after, thigh):
    zone, hp = (16, 78) if thigh else (13, 55)
    a, b = [load(path, zone, hp) for path in (before, after)]
    events = ['G3 zones', 'OMBULLET player', 'G3 hit 64\\(player\\) by 1']
    if thigh:
        events.extend(['CI_POS', 'CI_FRAME', 'CI_WIND', 'CI_HIT', 'CI_FEET ent 64'])
    for event in events:
        pattern = rf'^{event} .*'
        rows = re.findall(pattern, a, re.M)
        if not rows or rows != re.findall(pattern, b, re.M):
            raise ValueError(f'{after}: unmatched {event}')
    for log, limp in ((a, True), (b, thigh)):
        frame = re.search(r'^CI_FRAME ent 64 state chase t 17\.80 dist (\S+) speed (\S+) .* target 1$', log, re.M)
        contact = re.search(r'^CI_HIT ent 64 target 1 t (\S+)', log, re.M)
        if not frame or not contact:
            raise ValueError('missing pursuit or melee contact')
        dist, speed, hit = map(float, (*frame.groups(), contact[1]))
        walk = re.search(r'^CI_FEET ent 64 .* anim std_(?:waim_fwd_p_2|wnormal_n_pk_a) ', log, re.M)
        print('zone', zone, 'hp', hp, 'distance', dist, 'speed', speed, 'contact', hit)
        if limp:
            if not (walk and 50 < speed < 85 and dist > 180 and hit > 20):
                raise ValueError('expected limp missing')
        elif walk or not (speed > 200 and dist < 150 and hit < 19):
            raise ValueError('torso wound still slows the chase')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('torso', type=Path, nargs=2)
    parser.add_argument('thigh', type=Path, nargs=2)
    args = parser.parse_args()
    check(*args.torso, thigh=False)
    check(*args.thigh, thigh=True)
