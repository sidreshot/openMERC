#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check omshot p{view}{phase} from a static Low 480x270 off/on/off sweep.
Use fixed exposure, no snow, cl_gun 0, r_om_natural_slopes 0/1/0 and the
om_fxview positions below (append 0 0). Keep the player's PVS at the camera.
"""
from pathlib import Path
from subprocess import check_output
import sys

# map: (view index, camera, terrain rectangle, architecture or sky control)
scenes = {
    'irq2a': (0, '-3226 1773 -94 11 -102', (154, 112, 262, 186), (196, 40, 280, 94)),
    'sib2': (1, '692 -1306 96 0 130', (100, 60, 390, 241), (4, 6, 86, 36)),
    'sud3': (0, '2250 1781 -490 -15 -102', (120, 45, 355, 200), (6, 73, 57, 95)),
    'dm/sibctb1': (2, '91 -229 67 1 -149', (90, 40, 360, 220), (260, 12, 320, 36)),
}
view, camera, terrain, control = scenes[sys.argv[2]]
shots = Path(sys.argv[1]) / 'scrnshot'
images = [check_output(['magick', shots / f'p{view}{i}.tga', '-colorspace', 'Gray',
                        '-depth', '8', 'gray:-']) for i in range(3)]
assert all(len(image) == 480 * 270 for image in images)


def changes(rect):
    x0, y0, x1, y1 = rect
    idx = [480*y+x for y in range(y0, y1) for x in range(x0, x1)]
    return [sum(abs(im[k]-images[0][k]) >= 5 for k in idx) for im in images[1:]]


on, restored = changes(terrain)
base, noise = changes(control)
print(camera, 'terrain on/restored', on, restored, 'control', base, noise)
assert on > 100 + 2 * restored, 'no repeatable terrain change'
assert base <= 15 + noise, 'control region changed'
