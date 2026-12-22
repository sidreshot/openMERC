#!/usr/bin/python3
"""Check the shipped Survival preset, including delayed hidden spawns.

Fresh -user, nycctf1, om_botdebug 6, no gait overrides. Use the doorway
spot from common_preview.py, godmode, t27 quit. Render the crossing from
220 -125 28 facing -X through the last runner, not just the first pair.
Pass an optional pre-change log to compare movement and combat.
"""
import argparse
from pathlib import Path
import re
from statistics import median


def check(path, before, upright=False):
    text = path.read_text(errors='replace')
    if not all(token in text for token in ('execing menus/om_survival_preview.cfg',
                                           'CI_HIT ', 'ShutdownGame')) or re.search(
            r'ERROR:|couldn.t play animation|Bad InitialSnapPosition', text):
        raise ValueError(f'{path}: incomplete menu run or game error')
    if before:
        old = before.read_text(errors='replace')
        for event in ('POS', 'HEARD', 'WIND', 'HIT'):
            pattern = rf'^CI_{event} .*'
            events = re.findall(pattern, text, re.M)
            if not events or events != re.findall(pattern, old, re.M):
                raise ValueError(f'{event} missing or changed')
            print(event, len(events))
    heights = []
    for gait, clip in ((1, 'cch_r_n_pk_n'), (3, 'cch_raim_fwd_mrs_2'), (2, 'std_raim_n_mrs_2')):
        if upright:
            clip = 'std_raim_n_mrs_2'
        samples = re.findall(rf'^CI_HEIGHT gait {gait} duck 0 clip {clip} head (\S+)', text, re.M)
        phases = {float(p) % 1 for p in re.findall(rf'^CI_FERAL gait {gait} phase (\S+)', text, re.M)}
        if len(samples) < 8 or len(phases) < 3:
            raise ValueError(f'{clip}: only {len(samples)} standing samples, {len(phases)} rendered phases')
        heights.append(median(map(float, samples)))
        print(clip, 'samples', len(samples), 'rendered phases', len(phases), 'head', round(heights[-1], 2))
    if upright:
        from common_feral import check_arms
        if min(heights) < 58 or re.search(r'^CI_HEIGHT gait \d+ duck 0 clip cch_', text, re.M):
            raise ValueError(f'crouched runner without a duck command: {heights}')
        check_arms(text)
        arms = re.findall(r'^CI_ARM .* drop (\S+) knee \S+ reach (\S+)', text, re.M)
        if any(float(drop) < 0.75 or float(reach) > 12 for drop, reach in arms):
            raise ValueError('raised elbow or extended hand during sprint')
    elif not (heights[0] < heights[1] < heights[2] - 4):
        raise ValueError(f'missing upright or distinct bent silhouette: {heights}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('--before', type=Path)
    parser.add_argument('--upright', action='store_true', help='require standing runs and low synchronized arms')
    args = parser.parse_args()
    check(args.log, args.before, args.upright)
