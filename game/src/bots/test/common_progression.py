#!/usr/bin/python3
"""Validate actual server output of common_progression.cfg on a fresh listen server."""
import re
import sys
from pathlib import Path

log = Path(sys.argv[1]).read_text(errors='replace')
assert 'ShutdownGame' in log and not re.search('overflowed|SnapPosition|^ERROR:', log, re.M)
assert 'wave 2 cleared, intermission' in log, 'fixture did not finish wave 2'
assert log.count('FIGHTER pick slot 1 role 2 skills 0 money 300') == 1, 'expected one free sapper choice'
grants = re.findall(r'FIGHTER supply slot 1 wave (\d+) grenades (\d+) LM (\d+) pouch (\d+) (\d+)', log)
assert grants == [('1', '10', '25', '0', '0'), ('2', '20', '50', '0', '0')], grants
ready = re.findall(r'CI_WAVE_HUD t (\S+) 1 0 10 1', log)
start = re.search(r'CI_WAVE_HUD t (\S+) 2 6 0 0', log)
assert len(ready) == 2 and start and abs(float(start[1]) - float(ready[1]) - 10) < .01, ready
print('sapper:', grants, 'ready:', ready, 'wave 2:', start[1])
