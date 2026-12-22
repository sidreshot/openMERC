#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""sib1 640x360, fov 95 Hor+, gl_fogmode 2, r_fullbright 1, r_om_snow 0.
Keep terrain smoothing on. Every 100 ms capture f00..f16 with om_fxview
X -2270 147 -12 240 0 0; X runs -3006..-2974 in steps of 4 then back.
Repeat with r_om_snow_rim 0: the wall is independent of the overhang.
"""
from pathlib import Path
from subprocess import check_output
import sys


def leak(shot):
    pixels = check_output(['magick', shot, '-crop', '130x36+160+106',
                           '-depth', '8', 'rgb:-'])
    assert len(pixels) == 130 * 36 * 3
    # The GLES sky is brighter. Separate blue sky from neutral snow grain.
    red = pixels[::3]
    sky = [r < 105 and b > r + 20 for r, b in zip(red, pixels[2::3])]
    assert sum(v for i, v in enumerate(sky) if i % 130 < 80) > 900, shot
    assert sum(r > 115 for r in red[129::130]) > 24, shot
    return sum(v for i, v in enumerate(sky) if i % 130 >= 98)


folder = Path(sys.argv[1]) / 'scrnshot'
counts = [leak(folder / f'f{i:02}.tga') for i in range(17)]
print('sky pixels in the snow wall:', counts)
assert max(counts) < 5, 'sky visible through a curved snow wall'
