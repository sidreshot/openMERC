#!/usr/bin/python3
"""Check rendered run -> healthy-hand contact in paired arm_drive OFF/ON logs.

Use common_repeat_wound.py's Preview spot, side camera, godmode and debug
settings. Fire once (~220 ms), render t14.5–20.2 and quit at t26. Aim
-100 11 (left) or -98 9 (right) for server t16.60, -100 13 (body) for
16.70. At 30 cap try +attack t15.27/15.36, at 60 High t15.17/15.27.
"""
import argparse
from pathlib import Path
import re


SHOTS = {'left': ('12', '16.60', '78'), 'right': ('9', '16.60', '78'),
         'body': ('13', '16.70', '55')}
LEFT, RIGHT = 'std_tknife_n_k_a', 'std_mslash_n_kp_n'


def check(part, old, new):
    for log in (old, new):
        if 'ShutdownGame' not in log or re.search(r'ERROR:|SnapPosition|overflow|couldn.t play animation', log):
            raise ValueError('incomplete or faulty run')
    if 'CI_ARMDRIVE ' in old or 'CI_ARMDRIVE ' not in new:
        raise ValueError('need separate arm drive off/on runs')
    for key in ('G3 zones', 'G3 hit 64\\(player\\) by 1', 'OMBULLET player', 'CI_NOISE ent 64',
                'CI_POS', 'CI_FRAME', 'CI_WIND', 'CI_HIT', 'CI_FEET ent 64'):
        a, b = (re.findall(rf'^{key} .*', text, re.M) for text in (old, new))
        if not a or a != b:
            raise ValueError(f'unmatched or missing {key}')
    zone, shot, hp = SHOTS[part]
    if (new.count('OMBULLET ') != 1 or f'hp 100->{hp} mesh 1' not in new or
            re.findall(r'^G3 zones (\d+) exit', new, re.M) != [zone] or
            re.findall(r'^CI_NOISE ent 64 kind 1 target 1 t (\S+)', new, re.M) != [shot]):
        raise ValueError('wrong wound or shot timing')
    if re.search(r'^CI_FEET ent 64 .* anim (?:std_trun|std_ashuffle|cch_)', new, re.M):
        raise ValueError('unexpected tactical or crouched clip')
    winds = [(float(t), clip) for t, clip in re.findall(r'^CI_WIND ent 64 target 1 t (\S+) anim (\S+)', new, re.M)]
    if len(winds) < 3 or {c for t, c in winds if t >= float(shot) + 7} != {LEFT, RIGHT}:
        raise ValueError('no return to alternating swings')
    # Associate each arm pair with the foot trace from the same Ghoul pass.
    # Other runners can be in view; shadow passes can duplicate timestamps.
    arm = r'CI_ARM gait 1 side %d phase \S+ lateral \S+ drop (\S+) knee \S+ reach (\S+)\n'
    drive = r'CI_ARMDRIVE gait 1 side %d sprint 1 bend \S+ down (\S+)'
    pattern = ('^' + arm % 0 + arm % 1 + r'CI_CONTACT gait 1 .*\nCI_FOOTXY ent 64 t (\S+) .*\n'
               + drive % 0 + '\n' + drive % 1)
    times = set()
    for row in re.findall(pattern, new, re.M):
        dl, l, dr, r, t, wl, wr = map(float, row)
        if float(shot) + .3 <= t < winds[0][0]:
            if not (dl >= .75 and dr >= .75 and l <= 12 and r <= 12 and wl > 5 and wr > 5):
                raise ValueError(f'raised elbow or extended hand during pursuit at {t}')
            times.add(t)
    if len(times) < 4 or max(times) - min(times) < .3:
        raise ValueError('not enough rendered pursuit after impact')
    claws = re.findall(r'^CI_CLAW ent 64 clip (\S+) play (\S+) age (\S+) phase \S+ reach (\S+) (\S+)', new, re.M)
    expected = {'left': [RIGHT] * 3, 'right': [LEFT] * 3, 'body': [RIGHT, LEFT, RIGHT]}[part]
    for (t, clip), hand in zip(winds, expected):
        if clip != hand or f'CI_HIT ent 64 target 1 t {t + .1:.2f} ' not in new:
            raise ValueError(f'wrong hand or missing contact at {t}')
        lead = [(float(l) - float(r)) * (1 if hand == LEFT else -1) for c, play, age, l, r in claws
                if c.lower() == clip and abs(float(play) - t) < .02 and .06 <= float(age) <= .14]
        if not lead or not all(v >= 12 for v in lead):
            raise ValueError(f'no clear rendered hand lead at {t}: {lead}')
    print(part, 'shot', shot, 'run samples', len(times), 'first hit', f'{winds[0][0]+.1:.2f}', 'contacts', len(expected))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('part', choices=SHOTS)
    parser.add_argument('baseline', type=Path)
    parser.add_argument('trials', type=Path, nargs='+')
    args = parser.parse_args()
    baseline = args.baseline.read_text(errors='replace')
    for trial in args.trials:
        check(args.part, baseline, trial.read_text(errors='replace'))
