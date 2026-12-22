#!/usr/bin/python3
"""common_sentry.cfg on dm/nycctf1, om_sentry_patrol 1, om_fxtrace 1,
quit at t59, fixedtime 33333.
Use --audio for a run with s_om_debug 12 and the mixer enabled.
--fast and --blast check om_sentry_fast 1 and om_sentry_blast 1 respectively.
--visual expects a rendered burst with om_sentry_debug 2.
"""
from pathlib import Path
import re
import sys

text = Path(sys.argv[1]).read_text(errors='replace')
assert 'ShutdownGame' in text and 'SENTRY load 50 ' in text
assert not re.search(r'overflowed|SnapPosition|^ERROR:|om_after: too many|OMBULLET', text, re.M)
rows = re.findall(r'SENTRY aim (\d+) gun (\d+) yaw (\S+) pitch (\S+) range (\d+) target (\d+) lined (\d+) ready (\d+)', text)
head = {}
for tick, gun, yaw, pitch, reach, target, lined, ready in rows:
    assert 0 <= int(reach) <= 768
    head[int(tick)] = float(yaw), float(pitch), int(target), int(lined), int(ready)
assert len({row[1] for row in rows}) == 1
speed, delay = (1.5, 4) if '--fast' in sys.argv else (1, 6)
assert all(b == a+1 and abs(head[b][0]-head[a][0]) <= 8*speed+.01 and abs(head[b][1]-head[a][1]) <= 4*speed+.01
           for a, b in zip(list(head), list(head)[1:]))
first = next(t for t in head if head[t][2])
sweep = [head[t][0] for t in head if t < first]
assert max(sweep)-min(sweep) > 75 and len(set(sweep)) > 60 and len(set(sweep)) < len(sweep)
shots = re.findall(r'SENTRY shot tick (\d+) ent (\d+) target (\d+) ammo (\d+) hp (\d+)->(-?\d+)', text)
assert abs(max(abs(b-a) for a,b in zip(sweep, sweep[1:])) - 3.8*speed) < .02
assert head[first][4] == first+delay
assert shots and int(shots[0][0]) >= first+delay
last, burst, kills = 0, 0, 0
for i, row in enumerate(shots):
    tick, gun, target, ammo, before, after = map(int, row)
    yaw, pitch, seen, lined, ready = head[tick]
    assert seen == target and lined and tick >= ready and ammo == 49-i
    assert all(head[t][2] == target for t in range(tick-delay, tick+1))
    assert after == before-20 or (0 < before <= 20 and after <= 0)
    kills += after <= 0
    burst = burst+1 if tick == last+1 else 1
    assert burst <= 4
    last = tick
assert 0 < kills < 6 and 'CI_HIT ent ' in text, (kills, len(shots))
assert any(int(b[0])-int(a[0]) == 1 for a,b in zip(shots, shots[1:]))
sprays = text.count('chunk type 32 material 35')
assert 0 < sprays <= len(shots), sprays
if '--visual' in sys.argv:
    pulses = {}
    for frame, gun, age in re.findall(r'SENTRY visual (\d+) id (\d+) lerp \S+ age (\d+) ms', text):
        pulses.setdefault((frame, gun), []).append(int(age))
    assert 4 <= len(pulses) <= len(shots), len(pulses)
    assert all(ages[0] == 0 and ages == sorted(ages) for ages in pulses.values()), pulses
if '--audio' in sys.argv:
    for name in ('load', 'deploy', 'servo', 'lock'):
        assert f'start sentry/mk2_{name}.wav' in text, name
    fire = 'heavy' if '--blast' in sys.argv else 'mk2_fire'
    assert text.index('start sentry/mk2_lock.wav') < text.index(f'start sentry/{fire}.wav')
    assert text.count(f'start sentry/{fire}.wav') == len(shots)
print('sweep', min(sweep), max(sweep), 'first contact/shot', first, shots[0][0],
      'shots', len(shots), 'kills', kills, 'sprays', sprays)
