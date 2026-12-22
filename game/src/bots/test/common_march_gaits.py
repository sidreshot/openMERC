#!/usr/bin/python3
"""Run common_upper.py's scenario at om_botdebug 6 with the preview gaits.
Compare the first unalerted yard crossing. No forced target or survivor move.
"""
import argparse
from collections import Counter, defaultdict
from pathlib import Path
import re

from common_upper import check


def crossing(text):
    yard = text.split('CI_STATE ', 1)[0]
    moving = {(ent, t) for ent, t, speed in re.findall(
        r'CI_FRAME ent (\d+) state idle t (\S+) dist -1.0 speed (\S+) fwd \d+ target 0', yard)
              if 13.5 <= float(t) <= 18 and float(speed) > 125}
    clips = defaultdict(Counter)
    for ent, t, clip in re.findall(r'CI_FEET ent (\d+) t (\S+) anim (\S+) ground 1', yard):
        if (ent, t) in moving:
            clips[ent][clip] += 1
    print('unalerted', {ent: dict(counts) for ent, counts in clips.items()})
    if len(clips) != 3 or any(sum(c.values()) < 6 for c in clips.values()):
        raise ValueError('need three sustained approaches')
    return clips


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('--before', type=Path)
    args = parser.parse_args()
    if not check(args.log):
        raise ValueError('incomplete approach, alert or melee')
    text = args.log.read_text(errors='replace')
    clips = crossing(text)
    expected = {'cch_r_n_pk_n', 'std_raim_n_mrs_2', 'cch_raim_fwd_mrs_2'}
    if any(len(c) != 1 for c in clips.values()) or {next(iter(c)) for c in clips.values()} != expected:
        raise ValueError('missing or changing unalerted gait')
    if args.before:
        old = args.before.read_text(errors='replace')
        if any(set(c) != {'cch_r_n_pk_n'} for c in crossing(old).values()):
            raise ValueError('expected original low run as control')
        for event in ('POS', 'STATE', 'WIND', 'HIT'):
            pattern = rf'^CI_{event} .*'
            samples = re.findall(pattern, text, re.M)
            if not samples or samples != re.findall(pattern, old, re.M):
                raise ValueError(f'{event} missing or changed')
            print(event, len(samples))
