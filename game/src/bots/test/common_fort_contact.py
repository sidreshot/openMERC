#!/usr/bin/python3
"""Read common_fort_contact.cfg logs; a wall beside a melee is not a target."""
import re
import sys
from pathlib import Path

for arg in sys.argv[1:]:
    text = Path(arg).read_text(errors='replace')
    assert 'ShutdownGame' in text and 'wave 2 started' in text
    assert not re.search('^ERROR:|overflowed|SnapPosition', text, re.M)
    assert text.count('FORT placed bags') == 3 and text.count('FORT placed wire') == 2
    before, after = text.split('omsetpos 168.0 1498.0', 1)
    assert re.search(r'CI_FRAME ent \d+ state attack .*target 1', before)
    assert 'FORT swipe' not in before and 'FORT break' not in before, 'struck cover beside the player'
    hits = re.findall(r'FORT swipe ent (\d+) wall (\d+) t ([\d.]+) hp (\d+)', after)
    assert hits, 'no blocked attacker reached the wall'
    print(Path(arg).parent.name, 'no side hits; blocked swipes:', len(hits), hits[:2])
