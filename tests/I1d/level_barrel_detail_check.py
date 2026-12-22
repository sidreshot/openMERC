#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check real18/19 draw payloads after level_barrel_detail_guards.cfg: GL3-log GLES3-log."""
import collections, json, re, sys
out = {}
for renderer, path in zip(("gl3", "gles3"), sys.argv[1:]):
    text = open(path, encoding="utf-8", errors="replace").read()
    assert "CORPSEQA_DONE" in text, (renderer, "missing post-event completion")
    assert not re.search(r"^ERROR:.*shader|shader.*failed|\bNaN\b", text, re.M | re.I)
    phase = "START"
    counts = collections.defaultdict(collections.Counter)
    for line in text.splitlines():
        if line.startswith("DETAIL_PHASE_"):
            phase = line.strip()[len("DETAIL_PHASE_"):]
        if line.startswith("OMFIREPASS "):
            m = re.search(r"heat (18\.0|19\.0).*detail (\d+)", line)
            if m:
                counts[phase][int(m[2])] += 1
    for phase in ("DEFAULT", "HIGH", "LOW", "MINIMAL", "CUSTOM", "RESTORED"):
        assert sum(counts[phase].values()) > 0, (renderer, phase, "no draws after event")
        wanted = int(renderer == "gl3" and phase in ("HIGH", "CUSTOM"))
        assert counts[phase][wanted] > 0 and not counts[phase][1 - wanted], (renderer, phase, counts[phase])
    out[renderer] = {k: dict(v) for k, v in counts.items()}
assert set(out) == {"gl3", "gles3"}, "supply both GL3 and GLES3 logs"
print(json.dumps(out, indent=2))
