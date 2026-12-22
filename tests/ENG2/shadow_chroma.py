#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""tsr1, 800x450, GL3 High, fixedtime 50000, sv_jumpcinematic 1.
Run --cfg twice with r_om_shadow_chroma 0 and 1, then pass the two -user paths.
Use --fallback on Low, GLES or with the film camera disabled.
"""
import argparse
from pathlib import Path
from statistics import fmean
from subprocess import check_output


def script():
    print('set scr_centertime -10\nset con_notifytime 0')
    print('om_after t5.5 "cmd heretic;set cl_gun 0;set scr_interface 0;set crosshair 0;'
          'set r_om_motionblur 0;set developer 0;set r_om_hdr_adapt_strength 0"')
    print('om_after t5.6 cmd omsetpos 1120 750 -505 -90 0')
    print('om_after t5.9 "r_om_camera;r_om_look;r_om_preset;r_om_shadow_chroma"')
    for i in range(45):
        t = 6 + i / 10
        y = 1130 - 24 * min(i, 40-i) if i < 40 else 1130
        if i == 40:
            print(f'om_after t{t:.1f} set r_om_shadow_chroma 0')
        print(f'om_after t{t:.1f} set om_fxview "1120 {y} -477 1 -90 0 0"')
        print(f'om_after t{t:.1f} omshot a{i:02}')
    print('om_after t10.9 quit')


def sample(run, i):
    rgb = check_output(['magick', run/'scrnshot'/f'a{i:02}.tga', '-scale', '200x112!',
                        '-depth', '8', 'rgb:-'])
    assert len(rgb) == 200*112*3
    return list(zip(rgb[::3], rgb[1::3], rgb[2::3]))


def check(before, after, fallback):
    def span(c):
        return max(c)-min(c)

    def luma(c):
        return .2126*c[0] + .7152*c[1] + .0722*c[2]

    for i in range(45):
        a, b = sample(before, i), sample(after, i)
        if fallback or i >= 41:
            assert a == b, f'frame {i}: fallback or reset changed'
        elif i < 40:
            dark = [(x, y) for x, y in zip(a, b) if 30 <= max(x) < 90 and span(x) >= 20]
            hot = [(x, y) for x, y in zip(a, b) if max(x) > 200]
            assert len(dark) > 100 and hot, 'missing wall or lamps'
            ratio = sum(span(y) for x, y in dark) / sum(span(x) for x, y in dark)
            drift = fmean(abs(luma(x)-luma(y)) for x, y in dark)
            lamps = fmean(abs(span(x)-span(y)) for x, y in hot)
            print(i, 'chroma ratio / luma error / lamp error', round(ratio, 3), round(drift, 2), round(lamps, 2))
            assert .45 < ratio < .9, 'shadow cast too strong or colour lost'
            assert drift < 1.5 and lamps < 4, 'brightness or lights changed'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cfg', action='store_true')
    parser.add_argument('--fallback', action='store_true')
    parser.add_argument('runs', nargs='*', type=Path)
    args = parser.parse_args()
    if args.cfg:
        script()
    else:
        check(*args.runs, args.fallback)
