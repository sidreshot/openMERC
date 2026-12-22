#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""dm/nycctf1 High, 768x432: approach the truck or brick without a test light.
Use the setup in microdetail.py with r_om_fxheat 0. For j=0,1 set
r_om_microdetail j. At 100 ms intervals for i=0..27 capture omshot
{surface}{j}{i:02d}, changing om_fxview 70 ms before each shot:
 metal: cmd omsetpos 675 398 77 -90 0; 663 (580-8*i) 100 0 -90 0 0
 brick: cmd omsetpos -1672 654 98 90 0; -1672 (474+8*i) 120 0 90 0 0
Skip the camera crossing the truck's rear panel. Compare the same patch
of screen below centerprint on each pass, averaging 2x2 to reduce grain.
"""
import argparse
from pathlib import Path
from statistics import fmean, pstdev
from subprocess import check_output


def sample(path):
    data = check_output(['magick', str(path), '-crop', '128x60+320+224',
                         '+repage', '-scale', '64x30!', '-depth', '8', 'gray:-'])
    assert len(data) == 64 * 30, path
    return data


def walk(run, surface):
    values = []
    for i in range(6, 27):
        a, b = [sample(run / 'scrnshot' / f'{surface}{j}{i:02d}.tga') for j in (0, 1)]
        delta = [y - x for x, y in zip(a, b)]
        values.append(pstdev(delta))
        print(f'{i * 100} ms mean {fmean(delta):.2f} contrast {values[-1]:.2f}')
    early, middle, near = [fmean(values[i:i+5]) for i in (0, 8, 16)]
    print(surface, 'early/middle/near:', round(early, 2), round(middle, 2), round(near, 2))
    assert early > 1.35 and middle > 1.65, 'relief appears only at close range'
    assert early > 0.35 * near, 'late contrast surge'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    parser.add_argument('surface', choices=['metal', 'brick'])
    args = parser.parse_args()
    walk(args.run, args.surface)
