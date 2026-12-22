#!/usr/bin/python3
"""Track a complete forecast, wave and recovery at the server's 10 Hz."""
from pathlib import Path
import re
import sys

log = Path(sys.argv[1]).read_text(errors='replace')
assert '==== ShutdownGame ====' in log
assert not re.search(r'^ERROR:|overflowed|did not link|Bad InitialSnapPosition', log, re.M)
assert 'wave 2 started, size 6' in log
if 'assault' in sys.argv:
    battle = log.split('wave 2 started, size 6')[1]
    assert 'godmode OFF' in log and 'test cleared wave 2' not in battle
    lost = set(re.findall(r'MIST lost ent (\d+)', battle))
    hits = re.findall(r'CI_HIT ent (\d+) target 1 t ([\d.]+) damage [1-9]', battle)
    assert any(ent in lost for ent, _ in hits), (lost, hits)
    assert 'ZOMBIE WINS' in battle and battle.count('MIST end tick') == 1
    assert 'MIST release' not in battle
    print('unassisted approach, first hit', hits[0], 'defeat cleared fog')
    sys.exit(0)
assert 'wave 2 cleared, intermission' in log
if 'off' in sys.argv:
    assert 'MIST ' not in log
    print('ordinary second wave')
    sys.exit(0)
phases = re.findall(r'^MIST (forecast|start|release|end) tick (\d+)', log, re.M)
assert [p for p,t in phases] == ['forecast','start','release','end'], phases
forecast,start,release,end = [int(t) for p,t in phases]
assert forecast < start < start + 30 < release and end == release + 20
cycle = 'cycle' in sys.argv
assert log.index('MIST forecast') < log.index('wave %d cleared, intermission' % (7 if cycle else 1))
if cycle:
    for wave in (7, 8):
        first = re.search(r'CI_WAVE_HUD t [\d.]+ %d (\d+) 0 0' % wave, log)
        assert first, wave
        announced = int(first[1])
        spawned = max(map(int, re.findall(r'CI_LIVE .* wave %d spawned (\d+)' % wave, log)))
        assert announced == spawned == 96, (wave, announced, spawned)
else:
    heard = {ent:round(float(t)*10) for ent,t,d in re.findall(
        r'CI_NOISE ent (\d+) kind 1 target 1 t ([\d.]+) dist ([\d.]+)', log)
        if start+30 <= float(t)*10 < release and float(d) > 512}
    lost = {ent:int(t) for ent,t,d in re.findall(r'MIST lost ent (\d+) tick (\d+) dist ([\d.]+)', log)
            if ent in heard and float(d) > 512 and int(t) >= heard[ent]+20}
    assert len(heard) >= 2 and heard.keys() == lost.keys(), (heard, lost)
    print('heard and lost', sorted(lost))
    rays = [(int(t), int(r)) for t, r in re.findall(r'SENTRY aim (\d+) gun .*? range (\d+)', log)]
    peaks = [max(r for t,r in rays if a <= t < b) for a,b in
             [(forecast,start), (start+30,release), (end,end+25)]]
    assert peaks[0] > 512 and peaks[1] == 512 and peaks[2] > 512, peaks
    print('sentry peak before, during, after:', peaks)
limits = {int(t):int(r) for t,r in re.findall(r'MIST limit tick (\d+) range (\d+)', log)}
for tick in range(start+1, release):
    f = min((tick-start)/30, 1)
    assert abs(limits[tick] - (1600 - 1088*f*f*(3-2*f))) <= 1, (tick,limits[tick])
print(phases, 'range', [limits[start+i] for i in (1,15,30)])
