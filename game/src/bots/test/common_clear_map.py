#!/usr/bin/python3
"""Compare dm/nycctf1 Survival baseline, clear-map and regular CTF logs.

Use g_om_spawntime 1 and developer 1 before map load. In the preview set
om_botdebug 5 and issue cmd ominv at t10.7. For the clear run and the
CTF control (deathmatch 4, om_survival 0) set om_survival_clear_map 1.
Optionally issue cmd listpickups twice on the cleared map across waves.
"""
import argparse
from pathlib import Path
import re


def load(path, mode):
    text = Path(path).read_text(errors='replace')
    rows = re.findall(r'MAP_PICKUPS mode (\d+) count (\d+) flags (\d+)', text)
    if len(rows) != 1 or int(rows[0][0]) != mode or 'ShutdownGame' not in text:
        raise SystemExit(f'{path}: wrong mode or incomplete run: {rows}')
    return text, tuple(map(int, rows[0][1:]))


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('baseline')
parser.add_argument('clear')
parser.add_argument('ctf')
parser.add_argument('--waves', action='store_true')
args = parser.parse_args()
base, before = load(args.baseline, 8)
clear, after = load(args.clear, 8)
_, control = load(args.ctf, 4)
print(f'pickups/flags: baseline {before}, clear {after}, CTF {control}')
if before[1] != 2 or before[0] <= before[1] or after != (0, 0) or control != before:
    raise SystemExit('unexpected map inventory')
for pattern in (r'Zombie Survive: base anchor .*', r'ominv: health .*',
                r'CI_LIVE t \S+ living 3 wave 1 spawned 3'):
    a, b = re.search(pattern, base), re.search(pattern, clear)
    if not a or not b or a.group() != b.group():
        raise SystemExit(f'missing or changed: {pattern}')
    print(b.group())
if 'OMMINE pickup' in clear:
    raise SystemExit('map mine replacement survived')
if args.waves:
    lists = re.findall(r'// begin pickup list.*?location\s*(.*?)// end pickup list', clear, re.S)
    if len(lists) != 2 or any(row.strip() for row in lists) or 'wave 3 started' not in clear:
        raise SystemExit('expected two empty pickup lists and wave 3')
