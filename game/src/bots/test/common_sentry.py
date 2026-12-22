#!/usr/bin/python3
"""Validate common_sentry.cfg on a listen server, not just a successful map load.

For LOG --swarm, add om_after t24 "set om_survival_test_zombies 25" before
exec and move quit to t69 (fixedtime 50000). Require a sustained burst and
exhaustion rather than a few isolated kills.
"""
import re
import sys
from pathlib import Path

log = Path(sys.argv[1]).read_text(errors='replace')
assert 'ShutdownGame' in log and not re.search(r'overflowed|SnapPosition|Segmentation fault|^ERROR:', log, re.M)
assert 'SHOP: sentry +1 -$400' in log
assert re.findall(r'SENTRY (preview|rotate|blocked|cancel|placed|load) ', log) == [
    'preview', 'rotate', 'blocked', 'cancel', 'preview', 'placed', 'load']
assert re.findall(r'SENTRY preview .* status (\d+)', log) == ['202', '201']
assert 'SENTRY rotate yaw -45' in log and 'yaw -90 ammo 0' in log
assert len(re.findall(r'^ominv: .* clip 18/18 ', log, re.M)) == 2
assert 'OMBULLET' not in log, 'placement fired the hand weapon'
reserves = re.findall(r'^ominv: .*? reserve (\d+) owned ', log, re.M)
assert int(reserves[-2]) - int(reserves[-1]) == 50, reserves
shots = re.findall(r'SENTRY shot tick (\d+) ent (\d+) target (\d+) ammo (\d+) hp (\d+)->(-?\d+)', log)
assert shots and any(int(x[-1]) <= 0 for x in shots), 'no lethal hits'
assert all(int(x[3]) == 49-i for i, x in enumerate(shots)), 'ammo drift'
gaps = [int(b[0])-int(a[0]) for a,b in zip(shots, shots[1:])]
assert gaps and min(gaps) == 1 and not re.search(r'Sentry: missing/invalid', log), gaps
if '--swarm' in sys.argv:
    assert len(shots) == 50, 'failed to empty the box'
    # WP_MPISTOL observed offsets 0..7, 9..15, 17..23, ... when held.
    assert any(gaps[i:i+8] == [1]*7 + [2] for i in range(len(gaps))), gaps
    assert '11111111' not in ''.join('1' if g == 1 else '.' for g in gaps), gaps
else:
    assert all(g == 1 for a, b, g in zip(shots, shots[1:], gaps)
               if a[2] == b[2] and int(a[5]) > 0), gaps
print('shots', len(shots), 'kills', sum(int(x[5]) <= 0 for x in shots), 'reserve', reserves, 'tick gaps', gaps)
