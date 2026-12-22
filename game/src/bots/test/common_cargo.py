#!/usr/bin/python3
"""Validate a solo common_cargo.cfg run against the authoritative log."""
import re
import sys
from pathlib import Path

log = Path(sys.argv[1]).read_text(errors='replace')
assert '==== ShutdownGame ====' in log and 'wave 2 cleared, intermission' in log
assert log.count('CARGO forecast ') == log.count('CARGO active ') == 1
assert log.index('CARGO forecast ') < log.index('FIGHTER pick ') < log.index('CARGO active ')
assert re.findall(r'CARGO cancel slot 1 (\w+)', log) == ['release', 'aim']
assert re.findall(r'CARGO open slot (\d+) ticks (\d+)', log) == [('1', '20')]
assert log.count('CARGO grant ') == 1
assert log.count('CARGO remove ') == 1
if '--lid' in sys.argv:
    # Start with om_survival_cargo_case 1 and om_survival_cargo_lid 1 before map.
    assert log.count('CARGO lid start') == 1
    assert log.index('CARGO open ') < log.index('CARGO lid start') < log.index('CARGO grant ') < log.index('CARGO remove ')
    opened, = map(float, re.findall(r'CARGO open slot 1 ticks 20 t ([\d.]+)', log))
    removed, = map(float, re.findall(r'CARGO remove t ([\d.]+) ent \d+ active 0', log))
    assert abs(removed - opened - 1.8) < .001, (opened, removed)
    assert log.count('CARGO begin ') == 3  # repeat Use on the open case does nothing
    assert 'CARGO_UI off' in log.split('CARGO grant ')[1].split('CARGO remove ')[0]
    print('Lid:', opened, '->', removed)
if 'CARGO_UI phase ' in log:
    steps = [int(x) for x in re.findall(r'CARGO_UI phase 2 step (\d+)', log)]
    # Hold a full 2 s; no full circle while the award is still pending.
    assert steps[-19:] == list(range(1, 20)), steps
    assert 'CARGO_UI off' in log.split('CARGO open slot')[-1]
grant = re.search(r'CARGO grant slot 1 gun (\d+) armor 0 grenades 10 LM 25', log)
assert grant
weapon = int(grant[1])
before, after = re.findall(r'ominv: health 100 weapon 3 clip (\d+)/18 reserve (\d+) owned ([\d ]+) damage_dir', log)
assert before[:2] == ('17', '132') and after[:2] == ('18', '200'), (before, after)
owned = set(map(int, before[2].split()))
assert 2 <= weapon <= 12 and weapon not in owned
assert set(map(int, after[2].split())) == owned | {weapon}
print('Cargo: release, aim, open 20 ticks; new gun', weapon, 'pistol 17/132 -> 18/200, grenades/LM 10/25')
