#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Use masonry_all.py capture settings, r_om_masonry 2. Compare both new
switches off vs on; pass --fallback for Low, GLES or r_om_masonry 0.
"""
import argparse
from pathlib import Path
from statistics import fmean, pstdev
from subprocess import check_output

import masonry_all


# Keys are the expected profile followed by an index within the scene.
SCENES = {
    'dm/nycctf1': [('brick0', 640, 832, 96, 90, False),
                   ('metal0', 675, 334, 99, 270, False),
                   ('metal1', -294, 1664, 4, 90, True)],
    'nyc3': [('brick0', 64, 944, 176, 90, False),
             ('brick1', 1168, 896, 80, 0, False)],
    'nyc1': [('brick0', 2048, -645, 66, 0, False)],
    'tsr1': [('brick0', -2416, 528, 420, 270, False),
             ('brick1', -1280, 760, 476, 90, False)],
    'dm/gerctf1': [('brick0', 672, 1880, 508, 270, False)],
}


def check(name, before, after, fallback):
    log = (after/'log').read_text(errors='replace')
    profiles = [line.strip()[7:] for line in log.splitlines() if line.startswith('  relief ')]
    errors = []
    for j, (key, *_) in enumerate(SCENES[name]):
        values = []
        for i in range(20):
            imgs = [str(run/'scrnshot'/f'{key}{i:02d}.tga') for run in (before, after)]
            pixels = check_output(['magick', *imgs, '-crop', '200x100+188+112', '+repage',
                                   '-scale', '100x50!', '-depth', '8', 'gray:-'])
            assert len(pixels) == 10000
            values.append(pstdev(a-b for a, b in zip(pixels[:5000], pixels[5000:])))
        print(name, key, profiles[j:j+1], *(round(v, 2) for v in values))
        if fallback:
            if max(values) >= 1.5:
                errors.append((key, 'fallback changed'))
        elif (profiles[j:j+1] != [key[:-1]] or fmean(values[:13]) < 1.0 or
              abs(values[13]-values[19]) > 1.5):
            errors.append((key, 'check profile, relief and recovery'))
    assert not errors, errors


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('map', choices=SCENES)
    parser.add_argument('--cfg', action='store_true')
    parser.add_argument('--fallback', action='store_true')
    parser.add_argument('runs', nargs='*', type=Path)
    args = parser.parse_args()
    if args.cfg:
        masonry_all.SCENES[args.map] = SCENES[args.map]
        # Stay inside the narrow space between facades in nyc3.
        masonry_all.script(args.map, short_walk=args.map == 'nyc3')
    else:
        check(args.map, *args.runs, fallback=args.fallback)
