#!/usr/bin/python3
"""Check common_wave_vote.cfg: abort, survive the old zone skip, hold, next break."""
import sys, re
from pathlib import Path
for path in sys.argv[1:]:
    log = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in log and not re.search(r'^ERROR:|overflowed|SnapPosition', log, re.M)
    def when(pattern):
        return [float(t) for t in re.findall(pattern, log)]
    first = when(r'CI_WAVE_HUD t ([\d.]+) 1 0 60 0 r:')
    assert len(first) == 1, 'missing 60-second preparation with explicit votes'
    start = when(r'WAVE_VOTE t ([\d.]+) slot 1 begin')
    cancel = when(r'WAVE_VOTE t ([\d.]+) slot 1 cancel')
    ready = when(r'WAVE_VOTE t ([\d.]+) slot 1 ready')
    wave = when(r'CI_WAVE_HUD t ([\d.]+) 2 6 0 0')
    assert len(start) == 2 and len(cancel) == len(ready) == len(wave) == 1
    assert start[0] < cancel[0] < start[0] + 2 and start[1] > first[0] + 10
    assert 1.999 <= ready[0] - start[1] <= 2.31 and wave == ready, (start, ready, wave)
    assert ' 3 0 0 f:' in log and re.search(r' 2 0 60 0 r:[i-p]', log), 'reset'
    assert 'VOTE_UI wave 1 ready 0/1' in log and 'VOTE_UI wave 2 ready 0/1' in log
    print(Path(path).parent.name, 'break', first, 'hold', start, 'cancel', cancel, 'wave 2', wave)
