#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""GL3 High, 576x324, fixedtime 50000, cheats 1. Append map to --cfg.
Compare r_om_tess_round 0/1 on tsr1 and arm1 with the same material settings.
"""
import argparse
from math import cos, radians, sin
from pathlib import Path
from statistics import fmean
from subprocess import check_output


BINS = {'tsr1': (-546, 1741, -93), 'arm1': (-201, -232, 17)}


def script(level, scene):
    x, y, z = BINS[scene]
    print('set scr_interface 0\nset crosshair 0')
    print('om_after t2 "cmd heretic;set developer 0;set cl_gun 0;set r_om_motionblur 0"')
    print('om_after t2.1 set r_om_pdlight_test "130 16 1 1 1"')
    print(f'om_after t2.1 set r_om_tess_round {level}')
    print('om_after t2.3 "r_om_tess;r_om_tess_round;r_om_tess_models"')
    for i in range(25):
        yaw = 15*i
        a, b = x+60*cos(radians(yaw)), y+60*sin(radians(yaw))
        at = f'om_after t{2.4+i/10:.1f}'
        print(f'{at} set om_fxview "{a:.2f} {b:.2f} {z+10} 5 {180+yaw} 0 0"')
        print(f'{at} omshot bin{i:02d}')
    print('om_after t5.2 quit')


def check(scene, dirs):
    for i, run in enumerate(dirs):
        log = (run/'log').read_text(errors='replace')
        assert f'"r_om_tess_round" is "{i}"' in log
        assert '"r_om_tess" is "8"' in log and '"r_om_tess_models" is "3"' in log
    diffs = []
    for i in range(25):
        frames = [str(run/'scrnshot'/f'bin{i:02d}.tga') for run in dirs]
        d = check_output(['magick', *frames, '-crop', '160x176+208+74', '+repage',
                          '-compose', 'difference', '-composite', '-depth', '8', 'gray:-'])
        diffs.append(fmean(d))
    print(scene, 'rounding MAE', *(round(v, 2) for v in diffs))
    if scene == 'tsr1':
        assert max(diffs) < 0.5, 'rectangular Pitch In bin bulged'
    else:
        assert min(diffs) > 1, 'round barrel lost tessellation'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('scene', choices=BINS)
    parser.add_argument('--cfg', choices=['0', '1'])
    parser.add_argument('runs', type=Path, nargs='*')
    args = parser.parse_args()
    if args.cfg is not None:
        script(args.cfg, args.scene)
    else:
        assert len(args.runs) == 2
        check(args.scene, args.runs)
