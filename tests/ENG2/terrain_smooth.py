#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""sib1, 640x360, fov 95, om_fxview -2944 -3000 75 8 90 0 0.
Take omshot v011/v021/v031 with r_om_terrain_smooth 0/1/0, radial sky,
snow off and fixed exposure. Measure a bend, not a change in shading.
--default: capture v001 before setting either terrain switch, then the same sequence.
"""
from pathlib import Path
from subprocess import check_output
import sys


def frame(name):
    path = Path(sys.argv[1]) / 'scrnshot' / (name + '.tga')
    pixels = check_output(['magick', path, '-colorspace', 'Gray', '-depth', '8', 'gray:-'])
    assert len(pixels) == 640 * 360
    return [pixels[i:i+640] for i in range(0, len(pixels), 640)]


def profile(image):
    # Start at the sky: at half resolution a stripe inside the rock can
    # have a stronger gradient than the silhouette (sib1, row 93).
    edge = []
    for y in range(83, 137):
        row = image[y]
        sky = sum(row[370:380]) / 10
        first = next(x for x in range(380, 416) if row[x] < sky - 7)
        edge.append(max(range(first-2, first+3), key=lambda x: sum(row[x-3:x])-sum(row[x:x+3])))
    return edge


def bend(edge):
    return max(2 * edge[i] - edge[i-12] - edge[i+12] for i in range(12, len(edge)-12))


images = [frame(name) for name in ('v011', 'v021', 'v031')]
a, b, c = map(profile, images)
print('peak bend (12px baseline), off/on/off:', *map(bend, (a, b, c)))
print('contour x every 5 rows:', a[::5], b[::5], c[::5])
bridge = [sum(abs(images[0][y][x] - im[y][x]) for y in range(150, 162)
              for x in range(327, 371)) / (12 * 44) for im in images[1:]]
print('bridge mean absolute luma delta:', *bridge)
assert max(bridge) < 4 and max(abs(x-z) for x, z in zip(a, c)) <= 2
assert 4 <= max(x-y for x, y in zip(a, b)) <= 16
assert bend(b) <= bend(a) - 2
if '--default' in sys.argv:
    initial = profile(frame('v001'))
    print('startup bend:', bend(initial))
    assert max(abs(x-y) for x, y in zip(initial, b)) <= 2, 'startup ridge not smoothed'