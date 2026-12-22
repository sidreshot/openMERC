#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare 576x324 omshot pairs on dm/nycctf1 (GL3 High; --fallback Low/GLES).

Use menus/om_survival_preview.cfg, cl_gun 0, cheats 1, cmd heretic, HUD and heat off.
For each camera below, cmd omsetpos x y (z-22) yaw pitch for visibility,
then set om_fxview "x y z pitch yaw 0 0". Requires ImageMagick.
Capture NAME0 / NAME1 with r_om_microdetail 0 / 1; then set
r_om_pdlight_test "180 10 0.87 0.74 0.57" and capture NAME2 / NAME3
with 1 / 0. Reset the light before changing views. Allow 100 ms to settle.
"""
import argparse
from pathlib import Path
from statistics import fmean, pstdev
from subprocess import check_output

VIEWS = {'brick': '-1672 654 120 0 90', 'asphalt': '716 1816 40 58 135',
         'slab': '-1180 225 82 54 30', 'metal': '675 398 99 9 -105',
         'far': '-590 1899 59 0 -295'}


def sample(path):
    pixels = check_output(['magick', str(path), '-crop', '360x156+72+80',
                           '+repage', '-depth', '8', 'gray:-'])
    assert len(pixels) == 360 * 156
    if path.stem.startswith('far'):
        # Garage doors only: the lower half includes nearby asphalt, the
        # loading dock and an animated pickup, not distant geometry.
        return pixels[:360 * 80]
    # Exclude the transient wave announcement, independent of scr_draw2d.
    return [v for i, v in enumerate(pixels) if i // 360 > 80 or i % 360 < 130 or i % 360 > 302]


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    parser.add_argument('--fallback', action='store_true')
    args = parser.parse_args()
    failed = []
    for name in VIEWS:
        shots = [sample(args.run / 'scrnshot' / f'{name}{i}.tga') for i in range(4)]
        for off, on in [(0, 1), (3, 2)]:
            diff = [b - a for a, b in zip(shots[off], shots[on])]
            drift, contrast = fmean(diff), pstdev(diff)
            print(name, on, 'mean / local delta:', round(drift, 2), round(contrast, 2))
            if args.fallback or name == 'far':
                ok = abs(drift) < 1 and contrast < 3.3  # temporal grain
            else:
                ok = abs(drift) < 5 and 3 < contrast < 26
            if not ok:
                failed.append((name, on))
    if failed:
        raise SystemExit(f'Check microdetail: {failed}')
