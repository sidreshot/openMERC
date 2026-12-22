#!/usr/bin/python3
"""Check one dm/nycctf1 shop break with the preview's red anchor.

Set cheats 1, om_botdebug 5, om_fxtrace 1, om_survival_clear_map 1,
om_survival_wave_pause 3 and om_survival_ground_ring 1 (0 for control).
Use om_after t10.7 'cmd heretic', t15 'set om_survival_test_clear_zombies 1',
t20 quit. Keep rendering enabled across the break. Pass the control first.
"""
import argparse
import math
from pathlib import Path
import re


def check(path, control):
    text = path.read_text(errors='replace')
    start = text.find('Zombie Survive: wave 1 cleared, intermission 3s')
    end = text.find('Zombie Survive: wave 2 started, size 6')
    if not 0 < start < end < text.find('ShutdownGame'):
        raise ValueError('missing wave transition or shutdown')
    if 'MAP_PICKUPS mode 8 count 0 flags 0' not in text:
        raise ValueError('expected clear-map preview with g_om_spawntime 1')
    boxes = text.count('svc_temp_entity 64\n')
    if control:
        if 'SHOP_' in text or not boxes:
            raise ValueError('control did not use the old marker exclusively')
        return f'control: {boxes} debug boxes'
    if boxes or 'SHOP_' in text[:start] or 'SHOP_' in text[end:]:
        raise ValueError('legacy marker or marker outside break')
    window = text[start:end]
    if window.count('SHOP_FLOOR ') != 1 or not re.search(
            r'SHOP_FLOOR t [\d.]+ shop 128\.00 1892\.00 132\.03 0\.000 0\.000 1\.000 36\n', window):
        raise ValueError('missing, repeated or misplaced floor fit')
    rows = re.findall(r'SHOP_RING t (\d+) z 132\.28 radius 36 alpha (\d+) rim 64\n', window)
    if not rows or len(rows) != window.count('SHOP_RING '):
        raise ValueError('incomplete rim or incorrect height or radius')
    times, alphas = zip(*[(int(t), int(a)) for t, a in rows])
    if times[-1] - times[0] < 2400 or any(not 0 <= b - a <= 150 for a, b in zip(times, times[1:])):
        raise ValueError('short capture or discontinuity')
    if min(alphas) > 65 or max(alphas) < 235 or any(
            abs(a - 150 - 104 * math.cos(t * math.tau / 1000)) > 1.1 for t, a in zip(times, alphas)):
        raise ValueError('incorrect pulse period or amplitude')
    return (f'{len(rows)} samples, {times[0]}..{times[-1]} ms, alpha {min(alphas)}..{max(alphas)}, '
            'z 132.03 + 0.25, radius 36, no legacy boxes or stale rim')


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('control', type=Path)
parser.add_argument('runs', type=Path, nargs='+')
args = parser.parse_args()
for log in [args.control, *args.runs]:
    try:
        print(log.parent.name, check(log, log == args.control))
    except ValueError as error:
        raise SystemExit(f'{log}: {error}') from error
