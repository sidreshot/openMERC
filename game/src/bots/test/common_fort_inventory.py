#!/usr/bin/python3
"""Stock tray -> use -> rotate/cancel -> commit -> next carried item."""
import re
import sys
from pathlib import Path

for path in sys.argv[1:]:
    text = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in text and not re.search('^ERROR:|overflowed|SnapPosition', text, re.M)
    assert 'SHOP: bags +1 -$100 ($250)' in text
    assert 'FORT preview bags OK' in text, 'purchased bags unavailable via selected itemuse'
    actions = ('KIT_TRAY 9 x1 ', 'SHOP_UI select 3 wire', 'KIT_TRAY 10 x1 ',
               'SHOP_UI select 3 bags', 'KIT_TRAY 11 x1 ', 'KIT_TRAY 11 x2 ',
               'SHOP_UI close escape', 'KIT_TRAY 10 x1 ', 'KIT_TRAY 11 x2 ',
               'FORT preview bags OK', 'FORT rotate 45', 'FORT cancel bags kits 2',
               'FORT placed bags tier 1 kits 1', 'KIT_TRAY 11 x1 ',
               'FORT placed bags tier 2 kits 0', 'KIT_TRAY 9 x1 ', 'KIT_TRAY 10 x1 ',
               'FORT preview wire OK', 'FORT placed wire tier 1 kits 0',
               'KIT_TRAY 9 x1 ', 'SENTRY preview', 'SENTRY cancel')
    cursor = 0
    for action in actions:
        cursor = text.index(action, cursor) + len(action)
    assert text.count('FORT placed') == 3
    clips = re.findall(r'ominv: .*? clip (\d+/\d+ reserve \d+)', text)
    assert len(clips) == 2 and clips[0] == clips[1], clips
    print(Path(path).parent.name, 'bags 2 -> 1 -> 0; wire 1 -> 0; sentry restored;', clips)
