#!/usr/bin/python3
"""Check real wallet deltas during a wave. Pass a log and expected dollars per kill.

Sentry: common_sentry.cfg (fixedtime 33333), add om_after t42 and t48
"set om_survival_test_buy ammo" before exec. Hand: common_floors.cfg
(fixedtime 100000), enable om_shotdebug, om_survival_personal_wallet,
om_survival_shop, om_survival_wave_hud and om_survival_common_{alert_ticks,
windup,hurt_alert}. Schedule t10.8 "cmd omsetpos 168 -96 24 174 20",
t14.1 +attack, t17 -attack, the same wallet probes at t13 and t18, quit t19.
"""
import re
import sys
from pathlib import Path

log = Path(sys.argv[1]).read_text(errors='replace')
rate = int(sys.argv[2])
assert 'ShutdownGame' in log and 'slot 1 balance 200' in log
assert not re.search(r'overflowed|SnapPosition|^ERROR:', log, re.M)
sentry = 'SENTRY placed' in log
if sentry:
    log = log.split('SHOP: sentry +1 -$400 ($800)', 1)[1]
start = 800 if sentry else 200
probes = list(re.finditer(r'test buy ammo -> REFUSED, wallet (\d+) -> (\d+)', log))
assert len(probes) >= 2 and 'cleared, intermission' not in log
shots = r'SENTRY shot' if sentry else r'OMBULLET player'
kills = list(re.finditer(shots + r' .*? hp [1-9]\d*->(?:0|-\d+)\b', log))
assert len(kills) >= 2 and probes[0].start() < kills[0].start() < kills[-1].start() < probes[-1].start()
for probe in probes:
    count = sum(k.start() < probe.start() for k in kills)
    expected = start + count * rate
    assert int(probe[1]) == int(probe[2]) == expected, (count, probe[0], expected)
print(shots, 'kills', len(kills), 'wallet', [int(p[1]) for p in probes])
