#!/usr/bin/python3
"""Fresh common_backlog.cfg; pass 'timeout' when omitting the final confirmation."""
import re
import sys
from pathlib import Path

log = Path(sys.argv[1]).read_text(errors='replace')
assert 'ShutdownGame' in log and not re.search('^ERROR:|overflowed|SnapPosition|ZOMBIE WINS', log, re.M)
assert 'Zombie Survive: wave 6 started' in log and 'FIGHTER_UI confirm 1 id 2' in log
assert log.count('FIGHTER supply') == 1 and 'wave 5 grenades 10 LM 25 pouch 0 0' in log
panels = re.findall(r'FIGHTER_UI open (\d+) role (\d+) slot (\d+) ids (\d+ \d+ \d+)', log)
assert [p[:3] for p in panels] == [('1', '0', '0'), ('2', '2', '1'), ('3', '2', '1'), ('4', '2', '2')], panels
assert panels[1][3] == panels[2][3]
assert log.count('FIGHTER_UI close escape') + log.count('FIGHTER_UI acknowledged 2') == 1
assert panels[2][3].split()[0] not in panels[3][3].split()
confirmed = [int(x) for x in re.findall(r'FIGHTER_UI confirm \d+ id (\d+)', log)]
assert len(confirmed) == (2 if 'timeout' in sys.argv else 3), confirmed
picks = re.findall(r'FIGHTER pick slot 1 role 2 skills (\d+) money (\d+)', log)
mask = 0
expected = [('0', '700')]
for skill in confirmed[1:]:
    mask |= 1 << (skill - 1)
    expected.append((str(mask), '700'))
assert picks == expected, picks
print(Path(sys.argv[1]).parent.name, 'slots:', [p[2] for p in panels], 'picks:', picks, 'one supply, wave 6')
