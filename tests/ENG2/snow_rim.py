#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""sib1 overhang, 640x360, FOV 95 Hor+, gl_fogmode 2, r_fullbright 1,
r_om_skyflow 0, r_om_snow 0. Keep r_om_terrain_smooth 1. Capture c{phase}{j}
for r_om_snow_rim default/0/1/0 at om_fxview -2923 Y 126 -21 89 0 0,
Y = -2475 + (-24,-12,0,12,24,12,0,-12,-24), one shot per position.
"""
from pathlib import Path
from subprocess import check_output
import sys


def contour(phase, j, control=None):
    name = Path(sys.argv[1]) / 'scrnshot' / f'c{phase}{j}.tga'
    im = check_output(['magick', name, '-colorspace', 'Gray', '-depth', '8', 'gray:-'])
    assert len(im) == 640 * 360
    ys = {}
    for x in range(226, 326):
        col = im[x::640]
        ys[x] = next(y for y in range(75, 150) if min(col[y:y+2]) > 130)
    # Suppress single-column texture noise only for the contour measurement.
    edge = {x: sorted((ys[x-1], ys[x], ys[x+1]))[1] for x in range(227, 325)}
    if control is not None:
        # High has dark flecks in the original snow. Check individual pixels
        # against the unmodified wall, not a blurred version of the new one.
        for x in edge:
            for y in range(edge[x]+3, 160):
                p = y*640+x
                assert im[p] > 90 or abs(im[p]-control[p]) < 10, ('hole', phase, j, x, y)
    return edge, im


def bend(y):
    return max(2*y[x] - y[x-10] - y[x+10] for x in range(250, 288))


def drift(a, b):
    return max(abs(a[x] - b[x]) for x in a)


frames = [[] for _ in range(4)]
for j in range(9):
    off, reference = contour(1, j)
    frames[1].append(off)
    for phase in (0, 2, 3):
        frames[phase].append(contour(phase, j, reference)[0])
for row in frames:
    print('peak bend (10 px):', *map(bend, row))
for j, (start, off, on, end) in enumerate(zip(*frames)):
    assert 9 <= bend(off) <= 15, ('wrong view', j)
    assert drift(off, end) <= 2 and drift(on, frames[2][8-j]) <= 2, ('recovery', j)
    assert 3 <= max(off.values()) - max(on.values()) <= 12, ('notch', j)
    assert bend(on) <= bend(off) - 3, ('sharp', j)
    assert max(abs(on[x] - off[x]) for x in range(227, 237)) <= 2, ('left ledge', j)
    if '--default' in sys.argv:
        assert drift(start, on) <= 2, ('default', j)
