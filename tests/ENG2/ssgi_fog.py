#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""sib1, FOV 95, 16:9, radial fog, skyflow/snow/HDR adaptation strength off.
Four matched camera sweeps: (r_om_ssgi, r_om_ssgi_fog) = (0,0), (1.5,0),
(1.5,1), (1.5,0). om_fxview -2978 (-2604+dy) 97 -6 73 0 0, dy =
0,0,-12,-24,-12,0,12,24,12,0. omshot f{phase}{frame} every 100 ms at 30/60.
Use --fallback on Low/GLES. Measure added light, not the albedo of the snow.
"""
import argparse
from pathlib import Path
from statistics import fmean
from subprocess import check_output

ap = argparse.ArgumentParser()
ap.add_argument('run', type=Path)
ap.add_argument('--fallback', action='store_true')
args = ap.parse_args()
shots = args.run / 'scrnshot'
w, h = map(int, check_output(['magick', 'identify', '-format', '%w %h', shots / 'f00.tga']).split())
assert w * 9 == h * 16


def gains(j):
    images = [check_output(['magick', shots / f'f{k}{j}.tga', '-colorspace', 'Gray',
                            '-depth', '8', 'gray:-']) for k in range(4)]
    assert all(len(im) == w * h for im in images)
    for x, y, width, height in [(483, 217, 20, 68), (656, 328, 24, 78), (540, 100, 48, 16)]:
        pixels = [i * w + t for i in range(round((y-height/2)*h/720), round((y+height/2)*h/720))
                  for t in range(round((x-width/2)*w/1280), round((x+width/2)*w/1280))]
        yield [round(fmean(im[p]-images[0][p] for p in pixels), 2) for im in images[1:]]


rows = [list(gains(j)) for j in range(10)]
for j, row in enumerate(rows):
    print(j, 'left / centre / sky, legacy-corrected-legacy:', *row)
for edge in range(3):
    old, new, back = [fmean(col) for col in zip(*(r[edge] for r in rows))]
    print(edge, 'mean added luma', *(round(x, 2) for x in (old, new, back)))
    if edge == 2 or args.fallback:
        assert max(map(abs, (old, new, back))) < 2, 'sky or fallback changed'
    else:
        assert min(old, back) > 6 and abs(old-back) < 3, 'missing baseline or stale history'
        assert abs(new) < 0.5 * min(old, back), 'fog is still bouncing at the crease'
        assert max(abs(r[edge][1]) for r in rows) < 0.8 * max(old, back), 'flash during motion'
