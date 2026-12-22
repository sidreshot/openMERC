#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""dm/nycctf1: use the microdetail.py capture recipe with microdetail on,
now toggling r_om_metal_sheen instead. Use these six om_fxview positions,
576x324. For --glide use 768x432, cmd omsetpos 675 398 77 -105 9 and
capture glide{switch}{i:02d} every 100 ms for i=0..24 at (596+5*i,389,100),
pitch 2, yaw degrees(atan2(-65,657-x)). No test light for the glide.
"""
import argparse
from pathlib import Path
from statistics import fmean, pstdev
from subprocess import check_output

VIEWS = {'metal': '675 398 99 9 -105', 'rust': '-432 2165 93 0 90',
         'chrome': '647 1429 69 0 -90', 'tank': '-220 2004 77 89 0',
         'brick': '-1672 654 120 0 90', 'slab': '-1180 225 82 54 30'}


def compare(folder, a, b, crop):
    old, new = [check_output(['magick', str(folder / (name + '.tga')), '-crop', crop,
                              '+repage', '-depth', '8', 'gray:-']) for name in (a, b)]
    assert len(old) == len(new) and len(old) > 1000
    delta = [y - x for x, y in zip(old, new)]
    return fmean(delta), pstdev(delta)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    parser.add_argument('--fallback', action='store_true')
    parser.add_argument('--glide', action='store_true')
    args = parser.parse_args()
    folder = args.run / 'scrnshot'
    if args.glide:
        values = []
        for i in range(25):
            mean, sd = compare(folder, f'glide0{i:02d}', f'glide1{i:02d}', '96x56+336+224')
            print(f'{100*i:4d} ms mean {mean:.2f} sd {sd:.2f}')
            values.append(mean)
        assert min(values) > 0.5 and max(values) - min(values) > 2, 'missing view response'
        assert max(abs(a-b) for a, b in zip(values, values[1:])) < 10, 'abrupt change'
    else:
        failed = []
        for name in VIEWS:
            for off, on in [(0, 1), (3, 2)]:
                mean, sd = compare(folder, name + str(off), name + str(on), '104x56+236+170')
                print(f'{name} {on}: mean {mean:.2f} sd {sd:.2f}')
                if args.fallback or name in ('brick', 'slab'):
                    ok = abs(mean) < 1 and sd < 3.5
                else:
                    ok = (2 if name == 'metal' else 0.5) < mean < 35 and sd > 2.1
                if not ok:
                    failed.append((name, on))
        if failed:
            raise SystemExit(f'Check metal sheen: {failed}')
