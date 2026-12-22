#!/usr/bin/python3
"""Fresh Preview with om_survival_auto_spawn 1, om_botdebug 4 and god mode.

Run common_horde.py --expected 3 --min-base 3 and common_intercept.py
separately for the march and wave-six radio direction. For --peer use
common_intercept.cfg with maxclients 2 and PeerTwo at 32 2152 152 before
the forecast. For --queue force test_zombies_near_player 1 until t17.
For --snapshots clear wave 1 at t20, wave_pause 4 and sample om_entdump
every 100 ms from t23.7 to t27.4 on the listen client.
"""
import argparse
import math
import re
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('log', type=Path)
parser.add_argument('--peer', action='store_true')
parser.add_argument('--queue', action='store_true')
parser.add_argument('--snapshots', action='store_true')
args = parser.parse_args()
text = args.log.read_text(errors='replace')
assert 'ShutdownGame' in text and not re.search('Bad InitialSnapPosition|ERROR:|Segmentation fault', text)
if not args.peer:
    assert 'living 3 wave 1 spawned 3' in text
if args.queue:
    held = re.findall(r'CI_LIVE t (\S+) living 0 wave 1 spawned 0', text)
    assert len(held) >= 5 and 'wave 1 cleared' not in text, held
if args.peer:
    assert 'PeerTwo has entered' in text and 'INTERCEPT ' not in text
    for pad in ('-536 1888 25', '258 2138 153'):
        assert f'CI_AUTO_DENY viewer 2 at ({pad})' in text
    assert 'living 32 wave 6 spawned 32' in text
if args.snapshots:
    wave = text.split('wave 2 started, size 6')[1]
    bots = set(re.findall(r'CI_POS ent (\d+)', wave))
    assert len(bots) == 6
    batch = re.search(r'CI_AUTO_BATCH t (\S+)', wave)
    assert batch, 'no second batch'
    start = float(batch[1])
    sampled = []
    for frame in text.split('om_entdump: real ')[1:]:
        stamp = re.search(r'game time ([\d.]+)', frame)
        assert stamp, 'client frame without game time'
        t = float(stamp[1])
        if start - 0.2 <= t <= start + 1:
            models = set(re.findall(r'^  ent (\d+) org', frame, re.M))
            assert '1' in models and not bots.intersection(models), (t, models)
            sampled.append(t)
    assert sampled and sampled[0] < start and sampled[-1] >= start + 0.9
    assert all(b - a < 0.11 for a, b in zip(sampled, sampled[1:]))
    print('hidden at birth:', len(bots), 'bots, client times', sampled)

players = {}
picks = []
for line in text.splitlines():
    view = re.search(r'CI_AUTO_VIEW slot (\d+) at \(([^)]+)\)', line)
    if view:
        players[view[1]] = tuple(map(float, view[2].split()))
    pick = re.search(r'CI_AUTO_PICK at \(([^)]+)\) nearest ([\d.]+)', line)
    if pick:
        xyz = tuple(map(float, pick[1].split()))
        distance = min(math.dist(xyz, p) for p in players.values())
        assert abs(distance - float(pick[2])) < 3, (distance, line, players)
        assert float(pick[2]) >= 220
        picks.append((distance, xyz, len(players)))
    if 'CI_AUTO_BATCH ' in line:
        players.clear()
assert len(picks) >= 3, 'no ranked hidden batch'
if args.peer:
    assert any(n == 2 for _, _, n in picks), picks
elif not args.queue:
    first = picks[:3]
    assert len({xyz for _, xyz, _ in first}) == 3
    assert first == sorted(first, key=lambda p: -round(p[0])), first
print('automatic spawns:', len(picks), 'first:', picks[:3])
