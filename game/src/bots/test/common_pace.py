#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check common sprint tiers against actual northbound travel on dm/nycctf1.

Use om_botdebug 6, cheats 1, om_survival_test_player_spot "114 584 69 -95",
om_after t10.7 "cmd heretic", t10.8 "cmd omsetpos 114 584 69 -95 8", t21 quit
with the menu preview. Supply a pace-off control, then pace-on captures.
Optionally pass --wave OFF ON for repeated spawns (see common_waves.py).
"""
import argparse
from collections import defaultdict
from pathlib import Path
import re
from statistics import median


def read(path):
    text = path.read_text(errors='replace')
    if 'ShutdownGame' not in text or 'SnapPosition' in text:
        raise ValueError(f'{path}: incomplete or invalid run')
    return text


def rolls(text):
    return [(int(e), int(p)) for e, p in re.findall(r'CI_PACE ent (\d+) percent (\d+)', text)]


def check(path, control=False):
    text = read(path)
    if not re.search(r'CI_HOLD .* speed 0\.00', text) or 'CI_HIT ' not in text:
        raise ValueError(f'{path}: missing freeze or contact')
    rates = dict(rolls(text))
    if len(rolls(text)) != (0 if control else 3) or len(rates) != len(rolls(text)):
        raise ValueError(f'{path}: missing or repeated pace roll')
    previous = {}
    speeds = defaultdict(list)
    for ent, time, y in re.findall(r'CI_STRIDE ent (\d+) t (\S+) speed [01] y (\S+)', text):
        ent, t, y = int(ent), float(time), float(y)
        if ent in previous:
            start, origin = previous[ent]
            if -200 < origin < y < 240 and 0.095 < t - start < 0.105:
                speeds[ent].append((y - origin) / (t - start))
        previous[ent] = t, y
    if len(speeds) != 3 or (not control and speeds.keys() != rates.keys()):
        raise ValueError(f'{path}: missing runners')
    for ent, samples in speeds.items():
        rate = rates.get(ent, 100)
        print(path.parent.name, ent, rate, len(samples), round(median(samples), 2))
        if len(samples) < 8 or abs(median(samples) - 254 * rate / 100) > 3:
            raise ValueError(f'{path}: wrong straight-line travel for {ent}')
    return set(rates.values())


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('control', type=Path)
parser.add_argument('runs', nargs='+', type=Path)
parser.add_argument('--wave', nargs=2, type=Path, metavar=('OFF', 'ON'))
args = parser.parse_args()
check(args.control, True)
tiers = set()
for run in args.runs:
    tiers.update(check(run))
if args.wave:
    before, after = map(read, args.wave)
    # A draw from the shared AI stream changes idle routing before a single
    # pursuer uses the new speed. Include the entity that spotted the player.
    def approach(text):
        alert = re.search(r'CI_STATE ent \d+ alert t [\d.]+', text)
        if not alert:
            raise ValueError('missing initial alert')
        return re.findall(r'CI_POS .*', text[:alert.start()]), alert.group()

    positions, alert = approach(before)
    if rolls(before) or not positions or approach(after) != (positions, alert):
        raise ValueError('changed idle approach or first detection')
    print('identical positions before alert:', len(positions), alert)
    spawns = rolls(after)
    if len(spawns) != 21 or len(set(spawns)) <= 12:
        raise ValueError('expected a new roll on wave slot reuse')
    tiers.update(rate for _, rate in spawns)
print('tiers:', sorted(tiers))
if len(tiers) < 2 or not tiers <= set(range(90, 101, 2)):
    raise ValueError('missing variation or invalid tier')
