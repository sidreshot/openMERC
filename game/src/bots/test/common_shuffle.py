#!/usr/bin/python3
"""Check actual announcements and activations, not the server's draw order."""
import re
import sys
from pathlib import Path

log = Path(sys.argv[1]).read_text(errors='replace')
assert '==== ShutdownGame ====' in log and 'godmode ON' in log
assert not re.search(r'^ERROR:|overflowed|Bad InitialSnapPosition|ZOMBIE WINS', log, re.M)
fixed = 'fixed' in sys.argv
weather = 'weather' in sys.argv
last = 8 if fixed else 16
forecast = r'^(CARGO forecast|INTERCEPT forecast|NIGHT tick \d+ phase forecast|MIST forecast)'
activation = r'^(CARGO active|INTERCEPT start|NIGHT tick \d+ phase first|MIST start)'
announced = [s.split()[0] for s in re.findall(forecast, log, re.M)]
started = [s.split()[0] for s in re.findall(activation, log, re.M)]
print(Path(sys.argv[1]).parent.name, 'forecasts:', announced, 'started:', started)
assert len(announced) >= last // 2, 'missing repeated cycles'
assert announced[:last//2] == started[:last//2]
assert started[0] != 'NIGHT'
assert all(a != b for a,b in zip(started, started[1:]))
if fixed:
    assert started == ['CARGO', 'NIGHT', 'INTERCEPT', 'MIST']
else:
    pool = {'MIST', 'NIGHT'} if weather else {'MIST', 'NIGHT', 'INTERCEPT', 'CARGO'}
    for i in range(0, last//2, len(pool)):
        assert set(started[i:i+len(pool)]) == pool

# The forecast precedes the intermission message. Cargo/weather activate
# before the wave-start log, the reserved group at first spawn.
spawned = {}
for num, count in re.findall(r'^CI_LIVE .* wave (\d+) spawned (\d+)$', log, re.M):
    spawned[int(num)] = max(spawned.get(int(num), 0), int(count))
assert spawned.get(1) == 3
for wave in range(2, last + 1):
    prev = f'Zombie Survive: wave {wave-1} cleared'
    before, after = log.split(prev + ', intermission', 1)
    block = before.rsplit('Zombie Survive: wave ', 1)[-1]
    assert len(re.findall(forecast, block, re.M)) == int(wave % 2 == 0), wave
    combat = after.split(prev+'\n', 1)[1].split(f'Zombie Survive: wave {wave} cleared, intermission', 1)[0]
    expected = 3 * 2**min(wave-1, 5)
    assert f'wave {wave} started, size {expected}\n' in combat, wave
    assert spawned.get(wave) == expected, (wave, spawned.get(wave), expected)
    assert len(re.findall(activation, combat, re.M)) == int(wave % 2 == 0), wave
    if 'INTERCEPT start' in combat:
        match = re.search(r'INTERCEPT start .* pack (\d+)', combat)
        assert match
        pack = int(match[1])
        assert 0 < pack <= expected, pack
    if 'phase first' in combat:
        assert 'phase second' in combat and 'phase end' in combat
    if 'MIST start' in combat:
        match = re.search(r'MIST release tick (\d+)', combat)
        assert match, wave
        release = int(match[1])
        assert f'MIST end tick {release + 20}\n' in after, release
    if 'CARGO active' in combat:
        assert 'CARGO remove' in combat
print('verified through wave', last)
