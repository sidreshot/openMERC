#!/usr/bin/python3
"""Compare the common_wander.py sight run, common_slouch off/on, om_botdebug 6.
Use the same switch settings for the other cvars. Render the yard at t31–36.
"""
import argparse
from collections import Counter
from pathlib import Path
import re
from statistics import median


def check(before, after):
    old, new = [p.read_text(errors='replace') for p in (before, after)]
    for text in (old, new):
        if 'ShutdownGame' not in text or re.search(r'ERROR:|SnapPosition|couldn.t play animation', text):
            raise ValueError('incomplete run')
    for name in ('POS', 'FRAME', 'HOLD', 'HEARD', 'STATE', 'WIND', 'HIT'):
        a, b = [re.findall('^CI_' + name + ' .*', text, re.M) for text in (old, new)]
        if not a or a != b:
            raise ValueError(f'{name} changed or missing')
    feet = {(e, float(t)): clip for e, t, clip in re.findall(
        r'CI_FEET ent (\d+) t (\S+) anim (\S+) ground 1 ', new)}
    samples = Counter()
    for e, t, v in re.findall(r'CI_FRAME ent (\d+) state idle t (\S+) dist -1.0 speed (\S+)', new):
        if not 11 < float(t) < 35 or float(v) != 0 and float(v) < 70:
            continue
        # CI_FRAME reports velocity before this tick's forward input.
        clip = feet.get((e, float(t)))
        if clip:
            samples[e, 'stop' if float(v) == 0 else 'walk', clip] += 1
    print(after.parent.name, dict(samples))
    for e in ('62', '63', '64'):
        for state, allowed in [('stop', {'std_istand_n_a_n', 'std_a_dwn_p_2'}),
                               ('walk', {'std_wnormal_n_pk_a', 'std_waim_fwd_p_2'})]:
            clips = {c: n for (bot, s, c), n in samples.items() if e == bot and state == s}
            if sum(clips.values()) < 6 or not clips.keys() <= allowed:
                raise ValueError(f'{e} {state}: {clips}')
    poses = re.findall(r'CI_SLOUCH gait (\d+) walk (\d+) pitch (\S+) drop (\S+) (\S+) us (\S+)', new)
    if 'CI_SLOUCH ' in old or {row[1] for row in poses} != {'0', '1'} or len({row[0] for row in poses}) < 2:
        raise ValueError('missing client poses or pose applied in control')
    for gait, walk, pitch, left, right, cost in poses:
        if not (0.1 < float(pitch) < 0.35 and float(left) > .93 and float(right) > .93):
            raise ValueError('arms raised or wrong upper-body lean')
    print('render passes', len(poses), 'median us', median(float(row[5]) for row in poses))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before', type=Path)
    parser.add_argument('after', type=Path)
    args = parser.parse_args()
    check(args.before, args.after)
