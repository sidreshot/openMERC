#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Implements: SPEC-400 particle motion/lifetime; SPEC-412 submitted sprites.
"""Check completed sof36 logs; not a substitute for reviewing the frame series.
Usage: gbfire_native_check.py native|native-full|proxy console.log [console.log ...]
"""
import collections
import json
from pathlib import Path
import re
import sys

SOURCE = re.compile(
    r"OMFIRESOURCE frame (\d+) t ([\d.]+) q (\S+) serial (\d+) run (\d+) "
    r"name (\S+) source (\d+) mode (\d+) ent (\d+) prim (-?\d+) tex (\S+) "
    r"tag (\d+) flags (\S+) org ([-\d.]+) ([-\d.]+) ([-\d.]+) "
    r"size ([\d.]+) ([\d.]+) age ([\d.]+) life ([\d.]+) alpha (\d+)"
)
DRAW = re.compile(r"OMFIREPASS .*?q (\S+) tex (\S+) tag (\d+) heat ([\d.]+)")


def check(path, native, full=False):
    text = Path(path).read_text(errors="replace")
    assert "BARRELQA_DONE" in text, "incomplete scenario"
    assert not re.search(r"\bNaN\b|shader.*failed|^ERROR:", text, re.I | re.M)
    sources, draws, particles = {}, [], collections.defaultdict(list)
    smoke = []
    tongues = set()
    tongue_sizes = []
    for line in text.splitlines():
        m = SOURCE.search(line)
        if m:
            v = m.groups()
            sources[v[2]] = (v[5], int(v[8]), int(v[9]))
            if v[5] == "gbfire" and int(v[8]) == 183:
                if int(v[9]) == -2:
                    tongues.add(int(v[3]))
                    tongue_sizes.append((float(v[16]), float(v[17])))
                sample = dict(t=float(v[1]), tag=int(v[11]), z=float(v[15]),
                              h=float(v[16]), w=float(v[17]), age=float(v[18]),
                              life=float(v[19]), alpha=int(v[20]))
                if v[10].endswith("gb_fire02"):
                    particles[int(v[3])].append(sample)
                elif v[10].endswith("gb_smoke01"):
                    smoke.append(sample)
        m = DRAW.search(line)
        # Pool addresses are reused between100ms trace samples; require the image too.
        if m and m[2].endswith("gb_fire02") and sources.get(m[1]) == ("gbfire", 183, 0):
            draws.append((int(m[3]), float(m[4])))
    assert particles and smoke and draws, "source/smoke/draw attribution missing"
    if full:
        assert len(tongues) >= 4, "legacy B3 tongues remain suppressed"
        # Original gbfire profile H<=13,W<=8; H growth<=1/s for life<=.55.
        assert all(h <= 13.56 and w <= 8.001 for h, w in tongue_sizes), "firevol B3 size multiplier remains"
    values = [x for group in particles.values() for x in group]
    if native:
        assert all(x[0] == 0 and x[1] != 15 for x in draws), "proxy still drawn"
        assert {x["tag"] for x in values + smoke} == {0}, "proxy payload still emitted"
        assert max(x["life"] for x in values) < 1, "flame deadline was extended"
        assert max(x["life"] for x in smoke) < 1, "smoke deadline was extended"
        moving = sum(max(x["z"] for x in group) - min(x["z"] for x in group) > 1
                     and max(x["h"] for x in group) - min(x["h"] for x in group) > .5
                     and max(x["alpha"] for x in group) - min(x["alpha"] for x in group) > 20
                     for group in particles.values())
        assert moving >= 3, "motion/shrink/fade not observed in distinct particles"
    else:
        assert (9, 15.) in draws, "old defect not reproduced"
        assert any(x["h"] == 18 and x["w"] == 24 and x["alpha"] >= 180 for x in values)
        moving = None
    return dict(log=str(path), source="gbfire/entity183/prim0", particles=len(particles),
                draws=len(draws), legacy_tongues=len(tongues), tongue_max_hw=[max(x[i] for x in tongue_sizes) for i in (0, 1)] if tongue_sizes else None, tags_heat=sorted(set(draws)), moving_shrinking_fading=moving,
                height_range=[min(x["h"] for x in values), max(x["h"] for x in values)],
                alpha_range=[min(x["alpha"] for x in values), max(x["alpha"] for x in values)],
                lifetime_range=[min(x["life"] for x in values), max(x["life"] for x in values)])


if __name__ == "__main__":
    assert len(sys.argv) >= 3 and sys.argv[1] in ("native", "native-full", "proxy"), __doc__
    print(json.dumps([check(p, sys.argv[1] != "proxy", sys.argv[1] == "native-full") for p in sys.argv[2:]], indent=2))
