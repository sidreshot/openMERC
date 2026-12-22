#!/usr/bin/python3
"""Compare repeated rendered common_coil doorway runs with strike_clock on.
Use om_botdebug 6, claws and run_clock. Include shadow and colour passes.
"""
import argparse
from collections import defaultdict
import math
from pathlib import Path
import re


def check(paths):
    phases = defaultdict(dict)
    for path in paths:
        text = path.read_text(errors='replace')
        if 'ShutdownGame' not in text or re.search(r'ERROR:|SnapPosition|\bnan\b', text, re.I):
            raise ValueError(f'incomplete capture: {path}')
        last = {}
        contacts = set()
        backwards = 0
        for ent, clip, start, age, phase in re.findall(
                r'^CI_CLAW ent (\d+) clip (\S+) play (\S+) age (\S+) phase (\S+)', text, re.M):
            key = ent, clip, start
            age, phase = float(age), float(phase)
            if not math.isfinite(age) or not 0 <= phase <= 1:
                raise ValueError('invalid pose')
            if key in last:
                t, p = last[key]
                backwards += age < t or phase < p
            last[key] = age, phase
            # Millisecond age and phase logs are rounded independently.
            samples = phases[clip, age].setdefault(path, [])
            samples.append(phase)
            if .06 <= age <= .14:
                contacts.add((ent, clip))
        print(path.parent.name, 'swings', len(last), 'rewinds', backwards)
        if backwards or len(contacts) < 4:
            raise ValueError('rewound or missing strike')
    if len(set(paths)) < 2:
        raise ValueError('need independent captures')
    for clip in ('STD_MSLASH_N_KP_N', 'STD_TKNIFE_N_K_A'):
        shared = {age: [v for seq in runs.values() for v in seq]
                  for (name, age), runs in phases.items() if name == clip and len(runs) >= 2}
        if not any(.06 <= age <= .14 for age in shared) or not any(age >= .19 for age in shared):
            raise ValueError(f'no matching contact and recovery: {clip}')
        spread = max(max(seq)-min(seq) for seq in shared.values())
        print(clip, 'matched ages', len(shared), 'max phase spread', round(spread, 4))
        if spread > .0021:
            raise ValueError('draw clock leaked into the strike')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', type=Path, nargs='+')
    check(parser.parse_args().logs)
