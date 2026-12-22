#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""dm/nycctf1: compare GL3 High with r_om_local_air 0 and 1, or --fallback.
Run --cfg before map using a fresh profile and FOV 95 Hor+. Set r_om_local_air
explicitly in both profiles, including GLES where it is not registered.
For automatic placement use --cfg --auto, r_om_local_air 0 and r_om_air_auto
0 vs fresh High (-1) or explicit 1. This checks the legacy cones and window shafts;
air_fixtures.py checks High's natural lighting and the absence of night shafts.
"""
import argparse
from pathlib import Path
from statistics import fmean
from subprocess import check_output


def script(fps, auto):
    switch = 'r_om_air_auto' if auto else 'r_om_local_air'
    if auto:
        print('set r_om_air_natural 0')  # the NYC sky is dark
    else:
        print('set r_om_air_auto 0')  # isolate the manual layout even after switch-off
    print('set scr_centertime -10\nset scr_interface 0\nset crosshair 0\nset con_notifytime 0')
    print('om_after t2.0 "cmd heretic;cmd omsetpos 675 398 77 -105 9;set cl_gun 0;set developer 0;set r_om_motionblur 0"')
    print(f'om_after t2.2 "set fixedtime 0;set vid_maxfps {fps}"')
    print(f'om_after t2.4 "vid_maxfps;r_om_preset;r_om_volfog;r_om_beams_motes;{switch}"')
    views = [(590 + 8*i, 1727, 80, 0, 0) for i in range(14)]
    views += [(752, 1600, 116, -14, 0)] * 8
    views += [(470 + 8*i, -120, 91, -12, -10) for i in range(14)]
    views += [(920, -65 - 8*i, 110, -12, -72) for i in range(8)]
    # Close brick, facing away from both locations. Then return and disable.
    views += [(4, 1056, 91, 7, 29)] * 3 + [views[0]] * 7
    for i, (x, y, z, pitch, yaw) in enumerate(views):
        t = 2.5 + i/10
        if i == 49:
            print(f'om_after t{t:.1f} set {switch} 0')
        print(f'om_after t{t:.1f} set om_fxview "{x} {y} {z} {pitch} {yaw} 0 0"')
        print(f'om_after t{t:.1f} omshot air{i:02}')
    print('om_after t8.1 vid_maxfps\nom_after t8.2 quit')


def check(before, after, fallback):
    def frame(run, i):
        return check_output(['magick', run/'scrnshot'/f'air{i:02}.tga',
                             '-scale', '160x90!', '-depth', '8', 'gray:-'])
    # Each view pairs a lit area with a nearby surface that must stay clear:
    # asphalt/roof, dust/brick, panes/trailer, oblique shafts/foreground.
    areas = {
        3: ((40, 65, 120, 79), (40, 4, 120, 8)),
        17: ((62, 36, 98, 78), (0, 8, 28, 70)),
        30: ((55, 20, 112, 53), (0, 0, 38, 70)),
        40: ((0, 0, 140, 50), (120, 60, 160, 90)),
    }
    diff = []
    for i in range(54):
        a, b = frame(before, i), frame(after, i)
        assert len(a) == len(b) == 160*90
        delta = [abs(x-y) for x, y in zip(a, b)]
        diff.append(round(fmean(delta), 3))
        if i in areas:
            lit, clear = [fmean(delta[160*y+x] for y in range(top, bottom) for x in range(left, right))
                          for left, top, right, bottom in areas[i]]
            print('local/control', i, round(lit, 3), round(clear, 3))
            assert clear < 1.5
            assert (lit < 1.5 if fallback else lit > 4)
    for name, values in [('yard', diff[:14]), ('lamp', diff[14:22]), ('windows', diff[22:36]),
                         ('along', diff[36:44]), ('wall', diff[44:47]), ('off', diff[51:])]:
        print(name, *values)
    assert max(diff[44:47] + diff[51:]) < 1.5
    if fallback:
        assert max(diff) < 1.5
    else:
        assert min(fmean(diff[a:b]) for a, b in [(0, 14), (14, 22), (22, 36)]) > 1.5


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cfg', action='store_true')
    parser.add_argument('--auto', action='store_true')
    parser.add_argument('--fps', type=int, default=165)
    parser.add_argument('--fallback', action='store_true')
    parser.add_argument('runs', nargs='*', type=Path)
    args = parser.parse_args()
    if args.cfg:
        script(args.fps, args.auto)
    else:
        check(*args.runs, args.fallback)
