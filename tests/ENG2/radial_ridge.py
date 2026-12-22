#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""sib1, 480x270, same setup as radial_fog.py --angles, yaw 90.
Capture pitch 8 (v0) and -35 (v1) with radial fog on, snow off.
For each pitch omshot v{view}{phase}{frame}, frames 0,1 at 100 ms spacing
200 ms after each change: no fog (gl_fogmode 2), then gl_fogmode 0 with
r_om_radialsky 0/1/0. --fallback expects no change with radial fog disabled.
Use --low for the Low preset: the exposed rock is already almost
as bright as the fog. Check haze on the shaded underside of the bridge instead.
"""
import statistics
import subprocess
import sys
from pathlib import Path


def capture(view, phase):
    files = [Path(sys.argv[1]) / 'scrnshot' / f'v{view}{phase}{i}.tga' for i in range(2)]
    data = subprocess.check_output(['magick', *map(str, files), '-evaluate-sequence', 'mean',
                                    '-colorspace', 'Gray', '-depth', '8', 'gray:-'])
    assert len(data) == 480 * 270

    def patch(x, y, w=10, h=10):
        return statistics.mean(data[j*480+i] for j in range(y, y+h) for i in range(x, x+w))

    # Matched patches either side of the same right-hand ridge and on the near wall.
    y = 74 if view == 0 else 208
    mist = patch(262, 118 if view == 0 else 260, 9, 3) if '--low' in sys.argv else patch(235, y)
    return patch(279, y) - patch(309, y), patch(409, y), mist, patch(234, y-45)


for view in range(2):
    samples = [capture(view, p) for p in range(4)]
    print(view, 'ridge contrast / near / mist / upper:', [[round(x, 2) for x in row] for row in samples])
    clear, old, new, restored = samples
    assert max(abs(a-b) for a, b in zip(old, restored)) < 4, 'off did not recover'
    assert abs(old[1] - new[1]) < 3, 'near wall changed'
    if '--fallback' in sys.argv:
        assert max(abs(a-b) for a, b in zip(old, new)) < 4, 'leak into fallback'
    else:
        assert old[0] > 25 and old[2] > clear[2] + 20, 'wrong camera or fog inactive'
        assert 4 < new[0] < old[0] * .75, 'ridge still cuts the mist or disappeared'
        assert new[2] > clear[2] + 10, 'mist missing'
