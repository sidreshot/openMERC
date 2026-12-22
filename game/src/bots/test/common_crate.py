#!/usr/bin/python3
"""Compare common_waves.py runs with om_survival_crate 0 and 1 on nycctf1.
Enable om_survival_shop, om_survival_clear_map, om_survival_ground_ring,
om_survival_wave_hud and g_om_spawntime. Use cmd listpickups at t12 and t24.
This checks server state only; also capture the client from t14.8 to t18.9
at 100 ms with om_fxview "128 2010 220 36 270 0 0" and inspect the rim.
"""
import argparse
from pathlib import Path
import re


def read(path):
    log = path.read_text(errors='replace')
    assert 'ShutdownGame' in log and 'MAP_PICKUPS mode 8 count 0 flags 0' in log
    for line in log.splitlines():
        if line != 'NET_Socket ERROR: getaddrinfo:Address family for hostname not supported':
            assert not re.search(r'ERROR:|SnapPosition|overflowed', line), line
    lists = re.findall(r'// begin pickup list.*?location\s*(.*?)// end pickup list', log, re.S)
    assert len(lists) == 2 and not any(row.strip() for row in lists), lists
    return log


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--armory', action='store_true', help='require the full-height equipment rack')
parser.add_argument('control', type=Path)
parser.add_argument('crate', type=Path)
args = parser.parse_args()
off, on = read(args.control), read(args.crate)
assert 'SHOP_CRATE' not in off
rows = re.findall(r'^SHOP_CRATE t (\S+) ent (\d+) show ([01]) bottom (\S+) height (\S+)$', on, re.M)
assert len(rows) == on.count('SHOP_CRATE') == 4, rows
assert len({ent for _, ent, *_ in rows}) == 1, rows
assert [s for _, _, s, *_ in rows] == ['1', '0', '1', '0'], rows
floors = re.findall(r'^SHOP_FLOOR t (\S+) shop 128.00 1892.00 (\S+) ', on, re.M)
assert len(floors) == 2
for i, (t, ent, visible, z, height) in enumerate(rows):
    start, floor = floors[i // 2]
    assert z == floor and float(height) > 0
    if args.armory:
        assert float(height) == 64, ('expected armory, not the ammo pickup', height)
    expected = float(start) + (0 if visible == '1' else 3)
    assert abs(float(t) - expected) < 0.01, rows
    assert f'CI_WAVE_HUD t {t} ' in on
for prefix in ('CI_WAVE_HUD', 'CI_LIVE', 'CI_POS', 'CI_STATE'):
    pattern = rf'^{prefix} .*$'
    before, after = (re.findall(pattern, text, re.M) for text in (off, on))
    assert before and before == after, (prefix, len(before), len(after))
    print(prefix, len(after), 'identical')
print('crate', rows)
