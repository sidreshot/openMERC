#!/usr/bin/python3
"""Check the forecast against actual movement at the red flag, not spawn bearings."""
import re
import sys
from pathlib import Path

log = Path(sys.argv[1]).read_text(errors='replace')
assert '==== ShutdownGame ====' in log
opening = 'opening' in sys.argv[2:]
rack = opening or 'rack' in sys.argv[2:]
number = 2 if opening else 6
size = 6 if opening else (96 if rack or 'full' in sys.argv[2:] else 32)
start = f'wave {number} started, size {size}'
assert start in log
wave = log.split(start)[1].split(f'wave {number} cleared, intermission')[0]
if rack:
    assert log.index('godmode OFF') < log.index('FIGHTER pick ') < log.index(start)
    assert f'test cleared wave {number}' not in wave
else:
    assert 'wave 6 cleared, intermission' in log and f'wave 6 spawned {size}\n' in wave
if size == 96:
    assert 'CARGO active ' in log and 'phase second' in log
    assert 'living 56 wave 6 spawned 56' in wave
if 'off' in sys.argv[2:]:
    assert 'INTERCEPT ' not in log
    print('No intercept; wave 6 completed')
    sys.exit(0)
assert log.count('INTERCEPT forecast ') == 1, 'no unique advance warning'
assert log.index('INTERCEPT forecast ') < log.index(f'wave {number-1} cleared, intermission')
assert log.count('INTERCEPT start ') == 1 and log.count('INTERCEPT contact ') == 1
route, = re.findall(r'INTERCEPT start (west|east) ', log)
forecast, = re.findall(r'INTERCEPT forecast (west|east) ', log)
assert (route != forecast) == ('phase 3 pack' in wave) == ('change' in sys.argv[2:])
assert wave.index('INTERCEPT start ') < wave.index('CI_POS ')
if 'start radio/' in log:
    calls = re.findall(r'start radio/(\w+).wav', log)
    expected = [f'call_{forecast}']
    if forecast != route:
        expected.append(f'change_{route}')
    assert calls == expected, calls
assert 'INTERCEPT contact ' in wave and 'CI_HIT ' in wave
assert wave.index('INTERCEPT contact ') < wave.index('CI_HIT ')
entries = {}
(release, count), = re.findall(r'INTERCEPT start \w+ t ([\d.]+) phase \d pack (\d+)', wave)
if opening:
    assert route == 'west' and int(count) == size
    assert re.search(r'INTERCEPT forecast west .* pack 6\n', log)
    assert 'wave 2 spawned 6\n' in wave and 'wave 2 spawned 3\n' not in wave
pack = set()
for bot, time, x, y, z in re.findall(r'CI_POS ent (\d+) t ([\d.]+) at \((-?\d+) (-?\d+) (-?\d+)\)', wave):
    if time == release:
        if route == 'west' and -540 <= int(x) <= -460 and 1880 <= int(y) <= 2070 and 20 <= int(z) <= 30:
            pack.add(bot)
        if route == 'east' and 250 <= int(x) <= 380 and 2130 <= int(y) <= 2210 and 150 <= int(z) <= 160:
            pack.add(bot)
    if rack and bot in pack and bot not in entries and route == 'west':
        assert int(x) >= -640, ('detour to the lower yard', bot, time, x, y, z)
    # Sample beyond the staging pads, not on them. A spawn is not an entry.
    if int(z) >= 140 and 2000 <= int(y) <= 2220:
        if -192 <= int(x) <= 48:
            entries.setdefault(bot, 'west')
        elif 170 <= int(x) <= 252:
            entries.setdefault(bot, 'east')
first = list(entries.values())[:8]
assert len(pack) == int(count), (pack, count)
if rack:
    # No godmode: the defender can die before the last stragglers arrive.
    hitter = re.findall(r'CI_HIT ent (\d+) target 1 t [\d.]+ damage [1-9]', wave)[0]
    assert hitter in pack and entries.get(hitter) == route, (hitter, pack, entries)
    assert len(entries) >= 3 and all(i in pack and entries[i] == route for i in list(entries)[:3]), entries
    print('Intercept: first hit from reserved pack', hitter, route, entries)
    sys.exit(0)
assert all(entries.get(i) == route for i in pack), (pack, entries)
assert len(first) == 8 and first.count(route) >= 6, (route, entries)
print('Intercept:', route, 'first eight', first, 'total at gates', len(entries))
