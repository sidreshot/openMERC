#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""dm/nycctf1 at 640x360, om_fxview (x y z pitch yaw), TAA off.
Capture {name}0..3 with r_om_bevel 0/1/1/0, 300 ms apart. Set
r_om_pdlight_test "210 10 0.87 0.74 0.57" for shots 2 and 3 only.
--wide: require a visible band in ambient light, not just a peak pixel.
--walk: two passes (off/on), bevel{pass}{i:02d}, 100 ms steps i=0..24,
yaw = -15 - 2.5*i degrees, camera (580-66*cos(yaw),324-66*sin(yaw),96),
pitch 0. Use cmd omsetpos 524 380 74 -45 0 to keep the truck in the PVS.
"""
import argparse
from pathlib import Path
from statistics import fmean, median
from subprocess import check_output

VIEWS = {'truck': '524 380 96 0 -45', 'rim': '702 1568 190 45 180',
         'flat': '576 1400 200 89 0', 'inner': '524 348 96 0 45'}


def profile(a, b, horizontal=False):
    # Sample along the edge, not across the entire image. Average adjacent
    # scanlines so a single noisy pixel cannot satisfy the test.
    def read(name):
        crop = '64x48+260+158' if horizontal else '48x64+296+192'
        data = check_output(['magick', str(root / (name + '.tga')), '-crop', crop,
                             '+repage', '-depth', '8', 'gray:-'])
        assert len(data) == 48 * 64
        return data
    delta = [abs(x-y) for x, y in zip(read(a), read(b))]
    # Median rejects the occasional animated spark crossing the truck.
    bands = [median(delta[i*64:i*64+64] if horizontal else delta[i::48]) for i in range(48)]
    # A pickup rotates just to the right of the truck. Only test the
    # projected edge (x=320) and its immediate neighbours there.
    if a.startswith(('truck', 'bevel')):
        bands = bands[16:32]
    if args.wide and a in ('truck0', 'rim0'):
        width = sum(v >= 7 for v in bands)
        print(a, 'ambient bands >= 7:', width, 'peak:', max(bands))
        if width < 6 or max(bands) < 18:
            failures.append(a + ' narrow')
    return max(fmean(bands[i:i+2]) for i in range(len(bands)-1))


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('run', type=Path)
    ap.add_argument('--fallback', action='store_true')
    ap.add_argument('--wide', action='store_true')
    ap.add_argument('--walk', action='store_true')
    args = ap.parse_args()
    root = args.run / 'scrnshot'
    failures = []
    if args.walk:
        values = [profile(f'bevel0{i:02d}', f'bevel1{i:02d}') for i in range(25)]
        print('edge delta, 0..2400 ms / 100 ms:', [round(v, 2) for v in values])
        if min(values[7:18]) < 3.5 or max(values) > 60 or max(
                abs(x-y) for x, y in zip(values[7:17], values[8:18])) > 5:
            failures.append('walk')
    else:
        for name in VIEWS:
            for a, b in [('0', '1'), ('3', '2')]:
                v = profile(name+a, name+b, name == 'rim')
                print(name, a, b, 'edge delta:', round(v, 2))
                active = not args.fallback and name in ('truck', 'rim')
                if not (3.5 < v < 60 if active else v < 3.5):
                    failures.append(name+a)
    if failures:
        raise SystemExit(f'Check bevel: {failures}')
