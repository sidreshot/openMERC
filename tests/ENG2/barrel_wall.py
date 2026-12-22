#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""dm/nycctf1 at 384x216, default FOV, cl_gun 0, scr_interface 0, cheats 1.
Run menus/om_survival_preview.cfg, cmd heretic. Capture 12 omshots per group
at 100 ms intervals, with 300 ms settling time after each change:
  cmd omsetpos 686 419 60 -90 14; om_fxview "686 419 82 14 -90 0 0"
  b000..b011 gl_dynamic 1; b100..b111 gl_dynamic 0
  cmd omsetpos 644 245 60 55 16; om_fxview "644 245 88 16 55 0 0"
  b200..b211 gl_dynamic 1; b300..b311 gl_dynamic 0
Pass the run directory. Requires ImageMagick. Use --no-glow for Low/GLES
without standing fire. To exercise occlusion there, omit --no-glow and use
r_om_pdlight_test "165 117 1 0.34 0.07" inside, "165 58 1 0.34 0.07" outside.
Negative control: r_om_dlight_occlusion 0 with the test light or High fire.
"""
import argparse
from pathlib import Path
from statistics import mean
import subprocess


def series(run, group, crop):
    paths = [run / 'scrnshot' / f'b{group}{i:02d}.tga' for i in range(12)]
    values = subprocess.check_output(['magick', *paths, '-crop', crop, '+repage',
                                      '-channel', 'R', '-separate', '-format',
                                      '%[fx:mean*255] ', 'info:'], text=True)
    samples = list(map(float, values.split()))
    assert len(samples) == len(paths)
    print(group, [round(v, 2) for v in samples])
    return samples


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    parser.add_argument('--no-glow', action='store_true')
    args = parser.parse_args()
    floor, dark = [series(args.run, g, '110x33+120+155') for g in (0, 1)]
    wall, unlit = [series(args.run, g, '75x35+244+80') for g in (2, 3)]
    leak = max(abs(v - mean(dark)) for v in floor)
    glow = max(wall) - mean(unlit)
    print('peak behind wall / exposed (red levels):', round(leak, 2), round(glow, 2))
    ok = min(mean(dark), mean(unlit)) > 5 and max(floor) - min(floor) < 2 and leak < 2
    raise SystemExit(0 if ok and (abs(glow) < 2 if args.no_glow else glow > 5) else 1)
