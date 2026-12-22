#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""dm/nycctf1, 512x288, TAA off, fixed view, use omshot at 0/800/1000 ms.
Set r_om_ssgi 0 then 1 at 100 ms. Capture each view as name0/1/2.tga:
corner 524 348 96 20 45; metal 675 398 99 9 -105; road -590 1899 59 25 -295;
sky -180 1200 245 -42 150 (om_fxview x y z pitch yaw). --fallback for Low/GLES.
"""
import argparse
from statistics import fmean
from subprocess import check_output
from pathlib import Path


def pixels(path, crop):
    return check_output(['magick', str(path), '-crop', crop, '+repage', '-depth', '8', 'rgb:-'])


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('run', type=Path)
    ap.add_argument('--fallback', action='store_true')
    args = ap.parse_args()
    errors = []
    for name, crop in [('corner', '340x166+90+78'), ('metal', '300x118+54+152'),
                       ('road', '300x136+70+72'), ('sky', '120x60+170+66')]:
        a, b, c = [pixels(args.run / 'scrnshot' / f'{name}{i}.tga', crop) for i in range(3)]
        assert len(a) == len(b) == len(c) and len(a) > 1000
        means = [fmean(y-x for x, y in zip(a[i::3], b[i::3])) for i in range(3)]
        drift = fmean(z-y for y, z in zip(b, c))
        print(name, 'RGB gain', [round(x, 2) for x in means], 'drift', round(drift, 2))
        if name == 'sky' or args.fallback:
            if max(map(abs, means)) > 1.0:
                errors.append(name)
        elif not (1.0 < max(means) < 22 and max(means)-min(means) > 0.5 and abs(drift) < 1.0):
            errors.append(name)
    if errors:
        raise SystemExit('Check SSGI: ' + ', '.join(errors))
