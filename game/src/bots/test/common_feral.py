#!/usr/bin/env python3
"""Compare preview logs at om_botdebug 6, control vs om_survival_common_feral 1.
Use an unobstructed view for the stride check, --waves for wave recycling.
For --heights use the common_sprint.py doorway scenario, sprint 2 on both
captures, and keep the same sprint_phase. The feet sample real server poses.
"""
import argparse
from pathlib import Path
import re
from statistics import correlation, mean, median


def check_arms(text):
    # Positive reach is forward (-Y); a trailing knee on that side is +Y.
    samples = {(g, i): {} for g in (1, 2, 3) for i in (0, 1)}
    for g, i, phase, x, down, knee, reach in re.findall(
            r'CI_ARM gait (\d+) side (\d+) phase (\S+) lateral (\S+) drop (\S+) knee (\S+) reach (\S+)', text):
        samples[int(g), int(i)][phase] = tuple(map(float, (x, down, knee, reach)))
    failures = []
    for key, poses in samples.items():
        if len(poses) < 8:
            raise ValueError(f'{key}: too few rendered arm phases')
        lateral, drop, knee, reach = zip(*poses.values())
        spread = max(map(abs, lateral))
        sync = correlation(knee, reach)
        travel = max(reach) - min(reach)
        print(key, 'phases', len(poses), 'spread', spread, 'drop', min(drop),
              'knee range', min(knee), max(knee), 'travel', round(travel, 2), 'sync', round(sync, 3))
        if not (spread < 0.42 and min(drop) > 0.40 and sync > 0.85 and travel > 6):
            failures.append(key)
    if failures:
        raise ValueError(f'flared, raised or unsynchronised arms: {failures}')


def contacts(text):
    # Side camera at 175 60 28 on the northbound flat segment (floor +0.125).
    # Count each client pose once, not once per shadow or colour pass.
    last = {}
    speeds = {1: [], 3: []}
    for gait, time, y, left, lh, right, rh in re.findall(
            r'CI_CONTACT gait (\d+) t (\S+) y (\S+) left (\S+) (\S+) right (\S+) (\S+)', text):
        g = int(gait)
        if g not in speeds:
            continue
        t, y, left, lh, right, rh = map(float, (time, y, left, lh, right, rh))
        feet = ((left, lh), (right, rh))
        if g in last:
            start, origin, prev = last[g]
            dt = t - start
            if -240 < origin < y < 265 and 0.005 < dt <= 0.105 and 230 < (y-origin)/dt < 280:
                speeds[g].extend(abs(a-b)/dt for (a, h), (b, k) in zip(feet, prev) if 0 < min(h, k) and max(h, k) < 7.125)
        last[g] = t, y, feet
    return speeds


def check_contact(control, test, bent_only=False):
    for key in ('FRAME', 'HEARD', 'WIND', 'HIT'):
        a, b = (re.findall('CI_' + key + ' .*', text) for text in (control, test))
        if not a or a != b:
            raise ValueError(key + ' changed or missing')
    if bent_only:
        for gait in (1, 2):
            pattern = rf'CI_STRIDE .*\nCI_HEIGHT gait {gait} .*'
            a, b = (re.findall(pattern, text) for text in (control, test))
            if len(a) < 8 or a != b:
                raise ValueError(f'gait {gait} stride changed or missing')
        for index, text in ((1, control), (0, test)):
            poses = re.findall(r'CI_STRIDE .*? speed (\d+) .*\nCI_HEIGHT gait 3 duck 0 clip cch_raim_fwd_mrs_2 ', text)
            if len(poses) < 8 or set(poses) != {str(index)}:
                raise ValueError('wrong bent stride speed or missing samples')
        check_arms(test)
    before, after = map(contacts, (control, test))
    for gait in before:
        if bent_only and gait != 3:
            continue
        a, b = before[gait], after[gait]
        print('gait', gait, 'low heel pairs', len(a), len(b))
        if min(len(a), len(b)) < 6:
            raise ValueError('insufficient contact samples')
        print('median speed along ground', round(median(a), 2), '->', round(median(b), 2))
        print('mean speed along ground', round(mean(a), 2), '->', round(mean(b), 2))
        if median(b) >= 0.9 * median(a) or mean(b) >= mean(a):
            raise ValueError('insufficient improvement')


def check(control, test, waves, heights):
    for text in (control, test):
        if 'ShutdownGame' not in text or re.search(r'ERROR:|couldn.t play animation', text):
            raise ValueError('incomplete capture or animation failure')
    for key in ('HEARD', 'WIND', 'HIT'):
        events = re.findall('CI_' + key + ' .*', test)
        if not events or events != re.findall('CI_' + key + ' .*', control):
            raise ValueError(key + ' changed or missing')
        print(key, len(events))
    posture = r'CI_FEET .* anim (?:std_xcrouch|cch_xcrouch|std_ashuffle|std_trun)\S* '
    before, after = [len(re.findall(posture, s.partition('CI_HEARD ')[2])) for s in (control, test)]
    print('ordinary transitions', before, '->', after)
    if after or (waves and not before):
        raise ValueError('ordinary pose leak or missing wave control')
    if waves or heights:
        clips = {1: 'cch_r_n_pk_n', 2: 'std_raim_n_mrs_2', 3: 'cch_raim_fwd_mrs_2'}
        runs = {1: [], 2: [], 3: []}
        for gait, duck, clip, height in re.findall(r'CI_HEIGHT gait (\d+) duck (\d+) clip (\S+) head (\S+)', test):
            expected = clips[1 if int(duck) else int(gait)]
            if clip != expected:
                raise ValueError(f'gait {gait}, duck {duck}: {clip} instead of {expected}')
            if not int(duck):
                runs[int(gait)].append(float(height))
        if min(map(len, runs.values())) < 8:
            raise ValueError('missing heights')
    if waves:
        return
    if 'CI_FERAL ' in control:
        raise ValueError('control already has procedural arms')
    if heights:
        low, high, mid = [median(runs[k]) for k in (1, 2, 3)]
        print('head height low/mid/high', low, mid, high)
        if not (mid - low > 4 and high - mid > 4):
            raise ValueError('silhouettes too similar')
        steps = {clip: [] for clip in clips.values()}
        for ent, time, clip, left, right in re.findall(
                r'CI_FEET ent (\d+) t (\S+) anim (\S+) ground 1 .*? heels (\S+) (\S+)', test):
            diff = float(left) - float(right)
            if clip in steps and 13.8 <= float(time) <= 16 and abs(diff) > 3:
                steps[clip].append((ent, round(float(time) * 10), diff > 0))
        for clip, poses in steps.items():
            swaps = sum(a == b and 0 < u - t <= 5 and x != y
                        for (a, t, x), (b, u, y) in zip(poses, poses[1:]))
            print(clip, 'heel swaps', swaps)
            if swaps < 3:
                raise ValueError('no sustained stride: ' + clip)
    samples = {}
    for gait, phase, left, right in re.findall(r'CI_FERAL gait (\d+) phase (\S+) left (\S+) right (\S+)', test):
        samples.setdefault(int(gait), {})[float(phase)] = (float(left), float(right))
    if set(samples) != {1, 2, 3}:
        raise ValueError('missing rendered run variants')
    knees = {1: [], 2: [], 3: []}
    for gait, left, right in re.findall(r'CI_FERAL gait (\d+) .*? knees (\S+) (\S+)', test):
        knees[int(gait)].append((float(left), float(right)))
    for gait, poses in sorted(samples.items()):
        if len(poses) < 8:
            raise ValueError('too few distinct phases')
        left, right = zip(*poses.values())
        print(gait, len(poses), 'wrist reach L/R', min(left), max(left), min(right), max(right))
        if not (max(left)-min(left) > 3 and max(right)-min(right) > 3):
            raise ValueError('frozen arm')
        if not knees[gait] or any(l and r for l, r in knees[gait]):
            raise ValueError('missing swing or both legs twisted')
        peak = tuple(max(abs(x) for x in leg) for leg in zip(*knees[gait]))
        print('knee excursion', peak)
        if min(peak) < 0.15 or max(peak) > 6:
            raise ValueError('missing swing or excessive knee excursion')
        if gait == 2 and peak[1] < 2 * peak[0]:
            raise ValueError('lost asymmetric stride')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--waves', action='store_true')
    parser.add_argument('--heights', action='store_true')
    parser.add_argument('--contact', action='store_true', help='compare two feral runs for reduced sliding')
    parser.add_argument('--bent-contact', action='store_true', help='paired feral runs, bent cadence off then on')
    parser.add_argument('--arms', action='store_true', help='check both arms of each rendered runner')
    parser.add_argument('logs', nargs=2, type=Path)
    args = parser.parse_args()
    logs = [p.read_text(errors='replace') for p in args.logs]
    if args.arms:
        check_arms(logs[1])
    if args.contact or args.bent_contact:
        check_contact(*logs, bent_only=args.bent_contact)
    else:
        check(*logs, args.waves, args.heights)
