#!/usr/bin/python3
"""Compare matched common_claws.py captures with claws enabled in both.
Toggle only om_survival_common_coil; keep om_botdebug 6. Collect two
fighters through multiple left and right contacts, including recovery.
"""
import argparse
from collections import defaultdict
from pathlib import Path
import math
import re
import statistics


def check(before, after):
    control, trial = (p.read_text(errors='replace') for p in (before, after))
    for text in (control, trial):
        if 'ShutdownGame' not in text or re.search(r'ERROR:|SnapPosition|\bnan\b', text, re.I):
            raise ValueError('invalid run')
    def track(text):
        return re.findall(r'^CI_(?:STATE|HOLD|WIND|HIT|MISS|STRIDE|POS|FEET|RAKE|SHOULDER) .*', text, re.M)
    if not track(control) or track(control) != track(trial):
        raise ValueError('different server motion, feet or combat')
    hits = {(ent, round(float(t)*10)) for ent, t in re.findall(r'^CI_HIT ent (\d+) target 1 t (\S+)', trial, re.M)}
    samples = defaultdict(list)
    for ent, hand, play, age, x, y, z, foot in re.findall(
            r'^CI_COIL ent (\d+) hand ([LR]) play (\S+) age (\S+) shift (\S+) (\S+) (\S+) sole (\S+)', trial, re.M):
        age, x, y, z, foot = map(float, (age, x, y, z, foot))
        if not all(map(math.isfinite, (age, x, y, z))) or foot != 0 or abs(x) > 2.6 or not -6 <= y <= 0 or not -3 <= z <= 0:
            raise ValueError('unbounded torso or displaced feet')
        if (age <= 0 or age >= .24) and (x or y or z):
            raise ValueError('residual motion')
        samples[ent, hand, round(float(play)*10)].append((age, x, y, z))
    hands = defaultdict(set)
    complete = 0
    for (ent, hand, start), poses in samples.items():
        if (ent, start + 1) not in hits:
            continue
        peak = min(poses, key=lambda row: abs(row[0] - .1))
        if abs(peak[0] - .1) > .04:
            continue
        _, x, y, z = peak
        if not (x * (1 if hand == 'L' else -1) > 1 and y < -3 and z < -1):
            raise ValueError(f'weak or reversed strike: {ent} {hand} {peak}')
        if any(.15 <= t < .24 and y < fwd < 0 for t, _, fwd, _ in poses) and any(t >= .24 for t, *_ in poses):
            hands[ent].add(hand)
            complete += 1
    if 'CI_COIL ent ' in control or sum(len(h) == 2 for h in hands.values()) < 2:
        raise ValueError(f'insufficient two-sided follow-through {dict(hands)}')
    # At full load, the neck needs extra upward travel to keep the target
    # in sight. Check only reachable angles from the same draw pass.
    gaze = re.findall(r'^CI_GAZE ent (\d+) target 1 clip STD_(?:MSLASH|TKNIFE)\S+ aim (\S+) (\S+) before \S+ after (\S+)\n'
                      r'CI_NECK .*\nCI_COIL ent \1 hand . play \S+ age (\S+) ', trial, re.M)
    errors = [float(error) for _, yaw, pitch, error, age in gaze
              if .081 <= float(age) <= .119 and abs(float(yaw)) <= 60 and -28 <= float(pitch) <= 42]
    if not errors or max(errors) > .1:
        raise ValueError(f'lost reachable target at contact: {max(errors, default=None)}')
    def costs(text):
        data = sorted(float(v) for v in re.findall(r'^CI_CLAW .* us (\S+)', text, re.M))
        return len(data), statistics.median(data), data[int(.95*len(data))]
    print(after.parent.name, 'server', len(track(trial)), 'full strikes', complete, 'actors', sorted(hands),
          'claw passes, median/p95 us', costs(control), '->', costs(trial))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('control', type=Path)
    parser.add_argument('trial', type=Path)
    args = parser.parse_args()
    check(args.control, args.trial)
