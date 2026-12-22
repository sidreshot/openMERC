#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Pass stdout logs of sib1_flare.cfg, GL3 High, vsync off, CPU-limited.
Use three fresh runs. ABBA holds the same view past the first road flare.
"""
import re
import statistics
import sys
from pathlib import Path

ratios = []
for path in sys.argv[1:]:
    log = Path(path).read_text(errors='replace')
    assert 'omsetpos -3040.0 -2860.0' in log and 'ref_gl3.so as rendering backend' in log
    rows = re.findall(r'^OMSPOT flare(\d) frames (\d+) wall ([\d.]+)', log, re.M)
    assert [i for i, n, ms in rows if int(n) >= 80] == list('0123'), rows
    a, b, c, d = [float(ms) for _, _, ms in rows]
    print(path, 'wall ms off/on/on/off:', a, b, c, d)
    ratios.append((b + c) / (a + d))
assert statistics.median(ratios) < .85, 'no substantial frame-time gain near the flare'
