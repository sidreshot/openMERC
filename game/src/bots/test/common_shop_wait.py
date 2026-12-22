#!/usr/bin/python3
"""Check common_shop_wait.cfg using actual server HUD changes, not om_after times.

For --peer use a maxclients 2 preview, place host at 128 1848 156 and peer
at 150 1910 166. Clear at t21; open at t23/c25, Escape at t27/c32. Quit
at t44/c44. Both clients need om_shop_ui 1, developer 1 and rendering.
"""
import argparse
from pathlib import Path
import re

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('log', type=Path)
parser.add_argument('--peer', type=Path)
mode = parser.add_mutually_exclusive_group()
mode.add_argument('--control', action='store_true')
mode.add_argument('--deadline', action='store_true')
args = parser.parse_args()
log = args.log.read_text(errors='replace')
assert 'ShutdownGame' in log and 'SHOP_UI open 29 offers' in log
assert not re.search(r'overflowed|SnapPosition|@shop1 |^ERROR:', log, re.M)
if args.peer:
    peer = args.peer.read_text(errors='replace')
    assert 'Shutting down input' in peer and 'SHOP_UI open 29 offers' in peer
    assert 'SHOP_UI close escape' in log
    if not args.control:
        assert 'SHOP_UI close escape' in peer
rows = [(float(t), int(sec), int(ready)) for t, sec, ready in
        re.findall(r'CI_WAVE_HUD t (\S+) 1 0 (\d+) (\d+)', log)]
wave = re.search(r'CI_WAVE_HUD t (\S+) 2 6 0 0', log)
assert wave and rows
start = float(wave[1])
clear = rows[0][0]
print(args.log.parent.name, rows, 'wave 2:', start)
assert rows[0][1:] == (10, 1)
if args.control:
    assert all(ready for _, _, ready in rows) and abs(start - clear - 10) < .11
else:
    general = [(t, sec) for t, sec, ready in rows if not ready]
    assert general, 'ready skip continued with the panel open'
    assert abs(general[0][0] - clear - (2 if args.peer else 4)) < 1
    assert all(23.8 < t - clear + sec < 25 for t, sec in general)
    if args.deadline:
        assert 'SHOP_UI close inactive' in log and general[-1][1] == 1
        assert abs(start - clear - 24) < .01
    else:
        assert 'SHOP_UI close escape' in log
        after = [(t, sec) for t, sec, ready in rows if ready and t > general[0][0]]
        assert [sec for _, sec in after] == list(range(10, 0, -1))
        assert abs(after[0][0] - clear - (10 if args.peer else 8)) < 1
        assert abs(start - after[0][0] - 10) < .01
