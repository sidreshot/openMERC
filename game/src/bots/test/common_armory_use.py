#!/usr/bin/python3
"""Check common_armory_use.cfg with the full rack and two deployed sentries."""
import math
import re
import sys
from pathlib import Path

log = Path(sys.argv[1]).read_text(errors='replace')
assert 'ShutdownGame' in log and not re.search(r'overflowed|SnapPosition|too many pending|Segmentation fault|^ERROR:', log, re.M)
assert re.search(r'^SHOP_CRATE .* show 1 .* height 64\.00', log, re.M)
first, second = re.findall(r'^SENTRY placed (\d+) at .* ammo 0', log, re.M)
assert first != second
# Group events by aim, not just total count: the two guns are equally close.
phases = re.split(r'^omsetpos .* yaw=', log.split('SENTRY placed ')[-1], flags=re.M)[1:]
assert [p.splitlines()[0] for p in phases] == [
    '270 pitch=16', '-45 pitch=24', '-135 pitch=24', '90 pitch=0', '270 pitch=16', '270 pitch=16']
events = [re.findall(r'^(?:SHOP_UI (?:open|close)|SENTRY load .*|SHOP: .*)', p, re.M) for p in phases]
shop = ['SHOP_UI open', 'SHOP_UI close']
assert events == [shop, [f'SENTRY load 50 ent {second} ammo 50'],
                  [f'SENTRY load 50 ent {first} ammo 50'], [], [], shop], events
base = re.search(r'Zombie Survive: base anchor \((.*?)\)', log)
assert base
anchor = list(map(float, base[1].split()))
distances = []
for phase in phases:
    positions = re.findall(r'^CI_PREY ent 1 t \S+ at \((.*?)\)', phase, re.M)
    assert positions
    pos = positions[len(positions) // 2].split()
    distances.append(round(math.dist(list(map(float, pos)), anchor), 2))
assert distances[4] > 96 >= distances[5] and not re.search(r'^SHOP_CRATE .* show 0', phases[4], re.M), distances
reserves = re.findall(r'^ominv: .*? reserve (\d+) owned ', log, re.M)
assert reserves == ['132', '132', '32'], reserves
print('rack, second gun, first gun, away, outside, inside:', events, 'reserve', reserves, 'range', distances)
