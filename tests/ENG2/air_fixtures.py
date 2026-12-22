#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""tsr1 GL3 High, fixedtime 50000. Run --cfg scene at 576x324 with the intro
and --cfg metro at 800x450 with sv_jumpcinematic 1. Repeat with r_om_air_auto
0 and -1 (leave r_om_air_natural at -1), then pass the two -user directories in order.
"""
import argparse
from pathlib import Path
from statistics import fmean
from subprocess import check_output


def script(metro):
    print('set scr_centertime -10\nset con_notifytime 0')
    if metro:
        print('om_after t5.5 "cmd heretic;cmd omsetpos -605 1533 -67 56 7;set cl_gun 0;'
              'set scr_interface 0;set crosshair 0;set r_om_motionblur 0;set developer 0"')
        print('om_after t5.9 set om_fxview "-605 1533 -45 7 56 0 0"')
    start, count = (6, 25) if metro else (1, 8)
    for i in range(count):
        print(f'om_after t{start+i/10:.1f} omshot a{i:03}')
    print(f'om_after t{start+count/10+.3:.1f} quit')


def check(metro, off, on):
    w, h = (800, 450) if metro else (576, 324)
    for i in range(25 if metro else 8):
        a, b = [check_output(['magick', p/'scrnshot'/f'a{i:03}.tga', '-depth', '8', 'gray:-'])
                for p in (off, on)]
        assert len(a) == len(b) == w*h

        def delta(x, y, width, height):
            return fmean(abs(b[k]-a[k]) for row in range(y, y+height)
                         for k in range(row*w+x, row*w+x+width))

        if metro:
            # Across the tube, just below the diffuser. Both ends must contribute.
            left, centre, right = [delta(x, 125, 12, 24) for x in (306, 336, 366)]
            foot = delta(335, 230, 14, 26)
            print(i, 'left centre right foot', *[round(v, 2) for v in (left, centre, right, foot)])
            assert 2 < centre < 18 and min(left, right) > centre*.25 and foot < centre
        else:
            shaft = delta(306, 214, 48, 30)
            print(i, 'night window', round(shaft, 2))
            assert shaft < 1.5


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cfg', action='store_true')
    parser.add_argument('scene', choices=['metro', 'scene'])
    parser.add_argument('runs', nargs='*', type=Path)
    args = parser.parse_args()
    if args.cfg:
        script(args.scene == 'metro')
    else:
        check(args.scene == 'metro', *args.runs)
