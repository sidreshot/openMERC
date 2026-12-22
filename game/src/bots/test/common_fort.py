#!/usr/bin/python3
"""common_fort.cfg through the packed Preview with developer 1."""
import re
import sys
from pathlib import Path

for path in sys.argv[1:]:
    log = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in log and not re.search('^ERROR:|overflowed|SnapPosition', log, re.M)
    assert 'SHOP_UI select 3 wire' in log and 'SHOP_UI select 3 bags' in log
    assert log.count('SHOP: wire +1 -$150') == 1 and log.count('SHOP: bags +1 -$100') == 4
    assert 'SHOP: bags +1 -$100 ($450)' in log
    built = re.findall(r'FORT placed (\w+) tier (\d) kits (\d+)', log)
    assert built == [('bags','1','3'), ('bags','2','2'), ('bags','3','1'), ('wire','1','0')], built
    assert 'FORT rotate' in log and 'FORT cancel wire kits 1' in log
    assert 'FORT blocked MAX 3' in log and 'FORT cancel bags kits 1' in log
    assert 'FORT: BETWEEN WAVES ONLY' in log and 'wave 2 started' in log
    clips = re.findall(r'ominv: .*? clip (\d+/\d+ reserve \d+)', log)
    assert len(clips) == 2 and clips[0] == clips[1], clips
    print(Path(path).parent.name, built, clips)
