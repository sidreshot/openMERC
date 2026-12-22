#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check native repeated-light log and GL3/GLES quality guard logs."""
import collections, json, re, sys
out = {}
for path in sys.argv[1:]:
    text = open(path, encoding="utf-8", errors="replace").read()
    assert "BARRELQA_DONE" in text, (path, "no normal completion")
    assert not re.search(r"^ERROR:|shader.*failed|\bNaN\b", text, re.M | re.I)
    phases, phase = collections.defaultdict(list), "START"
    keys = collections.defaultdict(list)
    events = collections.Counter()
    for line in text.splitlines():
        line = line.strip()
        if line.startswith("LIGHT_"):
            phase = line
            events[phase] += 1
        m = re.match(r"OMBARRELCOUNT ms (\d+) live (\d+)", line)
        if m: phases[phase].append(int(m[2]))
        m = re.match(r"OMBARRELDRAW ms (\d+) key (\d+) radius ([0-9.]+).*held (\d+)", line)
        if m:
            assert 0 < float(m[3]) <= 112, line
            assert int(m[4]) == 0, ("persistent light hidden by hold", line)
            keys[int(m[1])].append(int(m[2]))
    for t, k in keys.items(): assert len(k) == len(set(k)), (t, "duplicate light key")
    for p in ("LIGHT_ON", "LIGHT_HIGH", "LIGHT_CUSTOM"):
        if p in phases: assert max(phases[p]) > 0, (path, p)
    for p in ("LIGHT_OFF", "LIGHT_END", "LIGHT_LOW", "LIGHT_MINIMAL"):
        if p in phases: assert phases[p][-1] == 0, (path, p, "light survived disable")
    if "LIGHT_ON" in events: assert events["LIGHT_ON"] == events["LIGHT_END"] == 3
    out[path] = {"events": dict(events), "live_ranges": {p: [min(v), max(v), v[-1]] for p,v in phases.items()}}
print(json.dumps(out, indent=2))
