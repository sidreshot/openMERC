#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""arm1, GL3 High, 800x450, cheats 1, fixedtime 50000, sv_jumpcinematic 1.
Run --cfg with r_om_model_bounce 0 and 1, then pass the two -user paths.
Use matching lighting caches. --fallback for Low, GLES or r_om_ambcube 0.
"""
import argparse
from pathlib import Path
from statistics import fmean
from subprocess import check_output


def script():
    print('set scr_centertime -10\nset scr_interface 0\nset crosshair 0\nset con_notifytime 0')
    # Test the model response, not the preceding frames held in the floor reflection.
    print('om_after t3.5 "cmd heretic;set developer 0;set cl_gun 0;set r_om_motionblur 0;'
          'set r_om_hdr_adapt_strength 0;set r_om_ssr_temporal 0"')
    print('om_after t4.0 "r_om_preset;r_om_ambcube;ghl_light_method;r_om_model_bounce"')
    for i in range(40):
        t = 5 + .1*i
        y = -180 + 2*abs(16-i) if i < 32 else -148
        if i == 32:
            print(f'om_after t{t:.1f} set r_om_model_bounce 0')
        print(f'om_after t{t:.1f} set om_fxview "-175 {y} 44 16 -110 0 0"')
        print(f'om_after t{t:.1f} omshot a{i:02d}')
    print('om_after t9.4 quit')


def check(before, after, fallback):
    for i in range(40):
        a, b = [run/'scrnshot'/f'a{i:02d}.tga' for run in (before, after)]
        if fallback or i >= 33:
            assert a.read_bytes() == b.read_bytes(), f'frame {i}: fallback or reset changed'
        elif i < 32:
            def delta(rect):
                pixels = [check_output(['magick', p, '-crop', rect, '+repage', '-depth', '8', 'rgb:-'])
                          for p in (a, b)]
                return [fmean(y-x for x, y in zip(pixels[0][k::3], pixels[1][k::3])) for k in range(3)]

            # The metal bin beside the brick wall; a corner of the wall as a control.
            rgb = delta('100x90+385+190')
            wall = delta('120x80+40+35')
            print(i, 'bin / wall', *(round(v, 3) for v in rgb+wall))
            assert .4 < rgb[0] < 24 and rgb[0] > rgb[2], 'missing or excessive warm fill'
            assert max(map(abs, wall)) < .5, 'whole scene brightened'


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
