#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""sib2 canyon, 480x270. Check matched camera sweeps (off/on/off).
At 100 ms intervals, j=0..16, yaw 130, pitch 0, start at (692,-1306,96),
move 3*(j-8) units left and 28*sin(pi*j/16) forward from that point.
Use omshot m{phase}{j:02}, cl_gun 0 and r_om_snow 0.
"""
from pathlib import Path
from subprocess import check_output
import sys

shots = Path(sys.argv[1]) / 'scrnshot'


def sky(phase, j):
    shot = shots / f'm{phase}{j:02}.tga'
    data = check_output(['magick', shot, '-crop', '65x60+67+110',
                         '-depth', '8', 'rgb:-'])
    assert len(data) == 65 * 60 * 3
    return sum(b > 45 and b > r + 30 for r, b in zip(data[::3], data[2::3]))


counts = [[sky(phase, j) for j in range(17)] for phase in range(3)]
print('sky pixels inside rock, off/on/off:', counts)
assert max(map(max, counts)) <= 3, 'sky visible through the canyon wall'
