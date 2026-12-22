#!/usr/bin/python3
"""Exercise common_fighter_ui.cfg with the packed Preview on a fresh GL3/GLES3 profile."""
import re
import sys
from pathlib import Path

for filename in sys.argv[1:]:
    log = Path(filename).read_text(errors='replace')
    assert 'ShutdownGame' in log and not re.search('overflowed|SnapPosition|^ERROR:', log, re.M)
    assert 'ZOMBIE SURVIVE - PREVIEW' in log and 'execing menus/om_survival_preview.cfg' in log
    actions = ['SHOP_UI fighter', 'FIGHTER_UI open 1', 'FIGHTER_UI select 1 id 2',
               'FIGHTER_UI close escape', 'FIGHTER_UI open 2', 'FIGHTER_UI confirm 2 id 1',
               'FIGHTER pick slot 1 role 1 skills 0 money 300', 'SHOP: sentry +1 -$300 ($0)']
    cursor = 0
    for action in actions:
        cursor = log.index(action, cursor) + len(action)
    assert log.count('FIGHTER pick') == 1
    states = re.findall(r'CI_WAVE_HUD t \S+ 1 0 \d+ [01] f:([a-h])', log)
    assert states and states[0] == 'e' and states[-1] == 'b', states
    print(Path(filename).parent.name, 'shop -> defer -> engineer -> sentry', states)
