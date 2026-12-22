#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run --cfg on arm1 (576x324, cheats, GL3 High, no opening cinematic).
Compare the three fresh -user paths in r_om_softtone order 0,1,2.
Use --fallback for Low, GLES or r_om_look 0; requires ImageMagick.
"""
import argparse
from pathlib import Path
from statistics import fmean
from subprocess import check_output


def script():
    print('set deathmatch 0\nset sv_jumpcinematic 1\nset scr_interface 0\nset crosshair 0\nset con_notifytime 0')
    print('om_after t2.0 "cmd heretic;set cl_gun 0;set developer 0"')
    print('om_after t2.2 "r_om_preset;r_om_look;r_om_softtone;r_om_masonry"')
    for i in range(21):
        t = 2.6 + i / 10
        print(f'om_after t{t:.1f} set r_om_pdlight_test "{min(i, 20-i)*50} 10 1 1 1"')
        print(f'om_after t{t:.1f} omshot s{i:02d}')
    print('om_after t4.9 quit')


def sample(run, i):
    shot = run / 'scrnshot' / f's{i:02d}.tga'
    pixels = check_output(['magick', str(shot), '-scale', '144x81!', '-depth', '8', 'gray:-'])
    assert len(pixels) == 144 * 81, shot
    return pixels


def check(runs, fallback):
    assert len(runs) == 3
    series = []
    for i in range(21):
        base, a, b = (sample(run, i) for run in runs)
        def delta(lo, hi):
            rows = [(x-y, z-y) for y, x, z in zip(base, a, b) if lo <= y < hi]
            return tuple(map(fmean, zip(*rows))) if rows else ()
        dark, light = delta(24, 65), delta(205, 244)
        errors = [fmean(abs(x-y) for x, y in zip(base, image)) for image in (a, b)]
        print(i, 'shadow', *(f'{v:.2f}' for v in dark), 'light', *(f'{v:.2f}' for v in light),
              'MAE', *(f'{v:.2f}' for v in errors))
        if fallback:
            assert max(errors) < 1.5, 'fallback changed'
        series.append((dark, light))
    if fallback:
        return
    for i in (0, 20):
        a, b = series[i][0]
        assert 3 < a < b < 28, 'missing or excessive shadow lift'
    a, b = series[10][1]
    assert -40 < b < a < -1, 'highlights not compressed'
    assert max(abs(a-b) for a, b in zip(series[0][0], series[-1][0])) < 3, 'shadow response did not settle'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cfg', action='store_true')
    parser.add_argument('--fallback', action='store_true')
    parser.add_argument('runs', type=Path, nargs='*')
    args = parser.parse_args()
    if args.cfg:
        script()
    else:
        check(args.runs, args.fallback)
