#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""dm/nycctf1, GL3 High, 1280x720, fov 95 Hor+, r_om_masonry 1 or 2.
Enable r_om_brick_courses 1 with the default facade and joint settings.
Run --cfg before map, then pass the resulting -user directory to this test.
"""
from pathlib import Path
from statistics import fmean, median, pstdev
from subprocess import check_output
import sys


def script():
    print('set scr_interface 0\nset con_notifytime 0\nset crosshair 0')
    print('om_after t2.0 "cmd heretic;cmd omsetpos 4 1056 69 29 7;set cl_gun 0;set developer 0;set r_om_motionblur 0"')
    print('om_after t2.2 "r_om_material;r_om_masonry;r_om_preset"')
    # Approach the reported angle, retreat, then pulse a light at rest.
    views = [(4, 1056-3*abs(i-10), 91, 7, 29) for i in range(21)]
    views += [(4, 1056, 91, 7, 29)]*7
    # Look straight across the join at z=96. Sample a second pair past the post.
    views += [(x, 1032, 96, 0, 90) for x in (52, 60, 68, 76, 84, 92, 100, 232, 240, 248, 256, 264, 272, 280)]
    for i, (x, y, z, pitch, yaw) in enumerate(views):
        time = 2.5 + i/10
        if 21 <= i < 28:
            power = (0, 80, 160, 240, 160, 80, 0)[i-21]
            print(f'om_after t{time:.1f} set r_om_pdlight_test "{power} 10 1 1 1"')
        print(f'om_after t{time:.1f} set om_fxview "{x} {y} {z} {pitch} {yaw} 0 0"')
        print(f'om_after t{time:.1f} omshot w{i:02}')
    print('om_after t7 quit')


def check(run):
    def crop(i, box):
        return check_output(['magick', run / 'scrnshot' / f'w{i:02}.tga',
                             '-crop', box, '+repage', '-depth', '8', 'gray:-'])
    jumps = []
    for i in range(28, 42):
        pixels = crop(i, '560x24+360+348')
        assert len(pixels) == 560*24 and pstdev(pixels) > 3
        rows = [pixels[j:j+560] for j in range(0, len(pixels), 560)]
        diff = [fmean(abs(a-b) for a, b in zip(x, y)) for x, y in zip(rows, rows[1:])]
        jumps.append(round(max(diff[10:13]), 2))
    print('peak step across z=96, gray levels:', *jumps, 'median', median(jumps))
    assert max(jumps) < 6, 'visible cut across a brick course'


if __name__ == '__main__':
    if sys.argv[1] == '--cfg':
        script()
    else:
        check(Path(sys.argv[1]))
