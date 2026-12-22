#!/usr/bin/python3
"""Check server timing, wear and unique targets in common_fort_wire.cfg."""
from collections import defaultdict
from pathlib import Path
import re
import sys

for arg in sys.argv[1:]:
    text = Path(arg).read_text(errors='replace')
    assert 'ShutdownGame' in text and not re.search('^ERROR:|overflowed|SnapPosition', text, re.M)
    assert text.count('FORT placed wire') == 2
    overlap, seen, hits, last = defaultdict(set), defaultdict(set), [], {}
    for line in text.splitlines():
        slow = re.match(r'FORT slow ent (\d+) wire (\d+) tick (\d+) scale ([\d.]+) unique (\d+)', line)
        if slow:
            ent, wire, tick, scale, count = slow.groups()
            overlap[ent, tick].add(wire)
            seen[wire].add(ent)
            assert scale == '0.510' and len(seen[wire]) == int(count), line
        cut = re.match(r'FORT cut ent (\d+) tick (\d+) hp (\d+) -> (\d+) wear (\d+)', line)
        if cut:
            ent, tick, hp, new, wear = map(int, cut.groups())
            assert hp - new == 4 and tick - last.get(ent, 0) >= 10, line
            last[ent] = tick
            hits.append((tick, wear))
    assert any(len(wires) == 2 for wires in overlap.values())
    removed = re.findall(r'FORT remove (\d+) t ([\d.]+) unique (\d+)', text)
    assert len(removed) == 2 and len(hits) == 24, (removed, hits)
    assert sorted(w for _, w in hits) == sorted(list(range(12))*2)
    for wire, when, count in removed:
        assert len(seen[wire]) == int(count) and (round(float(when)*10)-5, 0) in hits
    print(Path(arg).parent.name, len(hits), 'cuts; removals:', removed)
