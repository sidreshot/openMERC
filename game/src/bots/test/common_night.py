#!/usr/bin/python3
"""Check common_night.cfg and optionally common_night_approach.cfg logs."""
import re
import sys
from pathlib import Path

log = Path(sys.argv[1]).read_text(errors="replace")
assert 'ShutdownGame' in log and not re.search('overflowed|SnapPosition|^ERROR:', log, re.M)
assert log.count("wave 4 started, size 24") == 1
phases = re.findall(r"NIGHT tick (\d+) phase (\w+)", log)
assert [p for _, p in phases] == ["forecast", "first", "break", "warning", "second", "end"], phases
forecast, start, pause, warning, second, end = [int(t) for t, _ in phases]
assert start - forecast >= 39 and second - pause == 50 and second - warning == 20
packs = [(int(t), int(n)) for t, n in re.findall(r"NIGHT tick (\d+) spawned (\d+)/24", log)]
assert [n for t, n in packs] == [4, 8, 12, 16, 20, 24], packs
ticks = [t for t, n in packs]
assert ticks[1] == pause and ticks[2] == second and ticks[-1] < end
gaps = [b - a for a, b in zip(ticks, ticks[1:]) if a != pause]
assert sorted(gaps) == [3, 4, 4, 4], gaps
middle = log.split("NIGHT tick %d phase break" % pause)[1].split("NIGHT tick %d phase second" % second)[0]
assert "living 0 wave 4 spawned 8" in middle and "wave 4 cleared" not in middle
assert re.search(r"CI_WAVE_HUD t [\d.]+ 4 16 0 0", middle)
assert log.count("wave 4 cleared, intermission") == 1
assert "wave 4 cleared, intermission" in log.split("NIGHT tick %d phase end" % end)[1]
print("night", phases, "packs", packs, "short gaps", gaps)

if len(sys.argv) > 2:
    combat = Path(sys.argv[2]).read_text(errors="replace").split("wave 4 started, size 24")[1]
    assert "ShutdownGame" in combat and "test cleared" not in combat
    assert len(re.findall(r"phase warning", combat)) == 1
    warning_match = re.search(r"NIGHT tick (\d+) phase warning", combat)
    contact = re.search(r"CI_HIT ent \d+ target 1 t ([\d.]+)", combat)
    assert warning_match and contact
    cue = int(warning_match[1]) / 10
    hit = float(contact[1])
    assert hit - 3 <= cue <= hit + 2, (cue, hit)
    assert "living 24 wave 4 spawned 24" in combat
    print("street: warning", cue, "first contact", hit)
