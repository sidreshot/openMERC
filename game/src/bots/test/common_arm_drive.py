#!/usr/bin/python3
"""Upright preview on nycctf1, om_botdebug 7. Compare matching off/on pairs.

Use the common_menu_gaits spot, side camera 233 60 41 2 180, t12.5–15.7;
repeat t18.4–22 for the third runner. For --march look from 135 -528 184
3 180 at t10.8–12.4. For --shot use common_wounded_pose's low shot.
"""
import argparse
from collections import defaultdict
from math import isfinite
from pathlib import Path
import re
from statistics import correlation


def check(old, new, march, shot):
    for text in (old, new):
        assert 'ShutdownGame' in text and not re.search('ERROR:|SnapPosition|overflow|couldn.t play animation', text)
    events = ['CI_POS', 'CI_STATE', 'CI_FEET', 'CI_WIND', 'CI_HIT']
    if shot:
        events.extend([r'G3 hit 64\(player\)', 'G3 zones', 'OMBULLET player'])
    for event in events:
        a, b = (re.findall(rf'^{event} .*', text, re.M) for text in (old, new))
        if event == 'CI_FEET':
            # Even two controls can differ by hundredths on interpolated heel bolts.
            assert a and len(a) == len(b)
            for x, y in zip(a, b):
                assert x.split(' bolt ')[0] == y.split(' bolt ')[0], (x, y)
                assert all(abs(float(x.split()[i]) - float(y.split()[i])) < .05 for i in (-4, -2, -1)), (x, y)
        else:
            assert a and a == b, event + ' missing or changed'
    if shot:
        assert 'CI_ARMDRIVE ' in new and 'CI_ARMDRIVE ' not in old
        assert 'hp 100->78 mesh 1' in new
        walk = re.findall(r'CI_SLOUCH gait \d+ walk 1 pitch \S+ drop (\S+) (\S+)', new)
        assert len(walk) >= 8 and min(float(v) for pair in walk for v in pair) > .75
        print('matched low shot, wound walk samples', len(walk))
        return
    arms = defaultdict(dict)
    for gait, side, phase, lat, drop, knee, reach in re.findall(
            r'CI_ARM gait (\d) side (\d) phase (\S+) lateral (\S+) drop (\S+) knee (\S+) reach (\S+)', new):
        arms[gait, side][phase] = tuple(map(float, (lat, drop, knee, reach)))
    if not march:
        assert len(arms) >= 2
        for key, samples in sorted(arms.items()):
            lat, drop, knee, reach = zip(*samples.values())
            span = max(reach) - min(reach)
            print(key, 'samples', len(samples), 'wrist travel', round(span, 2))
            assert len(samples) >= 8 and max(map(abs, lat)) < .42 and min(drop) >= .75 and max(reach) <= 12
            assert correlation(knee, reach) > .85 and 17 < span < 34, 'short, excessive or out-of-phase swing'
    flex = defaultdict(list)
    for gait, side, sprint, bend, down in re.findall(
            r'CI_ARMDRIVE gait (\d) side (\d) sprint (\d) bend (\S+) down (\S+)', new):
        if int(sprint) == int(march):
            continue
        assert isfinite(float(down)) and float(down) > 5, 'wrist too high'
        flex[gait, side].append(float(bend))
    assert len(flex) >= 2 and (march or flex.keys() == arms.keys()), 'missing elbow samples'
    # An actor just entering the march camera may only show a single pose.
    if march:
        flex = {k: v for k, v in flex.items() if len(set(v)) >= 6}
        assert len(flex) >= 2, 'missing full approach cycle'
    for key, angles in sorted(flex.items()):
        print(key, 'elbow flexion', min(angles), max(angles))
        assert all(0 < a < 110 for a in angles) and max(angles) - min(angles) > (9 if march else 20)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('baseline', type=Path)
    parser.add_argument('test', type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--march', action='store_true')
    mode.add_argument('--shot', action='store_true')
    args = parser.parse_args()
    check(args.baseline.read_text(errors='replace'), args.test.read_text(errors='replace'), args.march, args.shot)
