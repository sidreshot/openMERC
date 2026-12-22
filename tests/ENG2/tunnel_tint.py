#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run tunnel_fog.py --cfg twice with r_om_tunnelfog 1, r_om_tunneltint 0/1.
Pass the two -user directories in order. Same camera, fixedtime and preset.
"""
import argparse
from pathlib import Path
from statistics import mean
from subprocess import check_output


def centre(run, i):
    rgb = check_output(['magick', run/'scrnshot'/f'a{i:02}.tga', '-scale', '160x90!',
                        '-crop', '16x21+72+35', '-depth', '8', 'rgb:-'])
    assert len(rgb) == 16*21*3
    r, g, b = (mean(rgb[k::3]) for k in range(3))
    return r-b, .2126*r + .7152*g + .0722*b, max(rgb[1::3])


def check(before, after):
    for i in range(58):
        old, new = centre(before, i), centre(after, i)
        print(i, *[round(x, 2) for x in old+new])
        # Red alone is not a brightness proxy once fog chroma changes.
        if 17 <= i <= 22:
            assert old[2] > 180 and new[2] >= old[2]-10, 'dim train lamps'
            assert abs(new[1]-old[1]) < 2, 'train lost in haze'
        if 38 <= i <= 51:
            assert 0 < new[0] < old[0]-4, 'distant fog cast'
            assert abs(new[1]-old[1]) < 6, 'distant fog brightness'
        if i >= 55:
            assert old == new, 'tint survived fog reset'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('runs', nargs=2, type=Path)
    check(*parser.parse_args().runs)
