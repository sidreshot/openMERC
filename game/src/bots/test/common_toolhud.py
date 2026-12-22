#!/usr/bin/python3
"""Check client tool readouts with common_engineer / common_medic + developer 1 and om_survival_tool_hud 1."""
from itertools import groupby
from pathlib import Path
import re
import sys


def states(path, tool, reequip=False):
    log = Path(path).read_text(errors='replace')
    assert 'Shutting down input' in log and not re.search(r'overflowed|^ERROR:', log, re.M)
    assert 'FIGHTER_UI acknowledged 1' in log or 'FIGHTER_UI confirm 1' in log
    assert not re.search(r'^(WRENCH:|INJECTOR[: ])', log, re.M)
    frames = re.findall(r'TOOL_HUD (\w+) value (\d+) target (\d+) step (\d+)', log)
    # common_medic.cfg re-equips at t43.5 and quits holding the injector.
    phases = [key for key, _ in groupby(row[0] for row in frames)]
    assert phases == ([tool, 'off', tool, 'off', tool] if reequip else [tool, 'off']), phases
    return [(int(v), int(t), int(s)) for name, v, t, s in frames if name == tool]


wrench = states(sys.argv[1], 'wrench')
assert wrench[0] == (55, 0, 0) and (55, 0, 0) in wrench[2:], wrench
for hp in (55, 65, 75):
    steps = [s for v, t, s in wrench if v == hp]
    assert steps[-5:] == [1, 2, 3, 4, 5], (hp, steps)
assert wrench[-1] == (85, 0, 0), wrench
print('wrench: interrupted, three full strokes, final', wrench[-1])
medic = states(sys.argv[2], 'injector', reequip=True)
assert medic[0] == (100, 0, 0) and medic[-1] == (100, 0, 0), medic
assert [s for v, t, s in medic if s] == [1, 2, 3, 4]
charge = [v for v, t, s in medic]
assert 0 in charge and charge[charge.index(0):] == sorted(charge[charge.index(0):])
print('injector: miss, contact, regen', min(charge), max(charge))
if len(sys.argv) > 3:
    ally = states(sys.argv[3], 'injector')
    assert any(v == 100 and 0 < hp < 100 for v, hp, _ in ally) and (50, 122, 0) in ally, ally
    print('ally: wound visible, healing in progress')
