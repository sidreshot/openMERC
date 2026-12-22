#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""GL3 High 576x324, fixedtime 50000, cheats 1, r_om_masonry 2.
Append map to --cfg. Compare r_om_mineral 0 vs 1, or --flat for Low/GLES.
"""
import argparse
from math import cos, radians, sin
from pathlib import Path
import re
from statistics import fmean, pstdev
from subprocess import check_output


# Texture, profile, camera at 48 units, pitch, yaw
SCENES = {
    'tsr1': [('subway/1_concrete_floor', 'concrete', 2226, 2426, -288, 90, -180),
             ('subway/1_tunnelwall', 'rock', 1357.6, 3143.7, -385.9, -16.9, 116.6)],
    'kos1': [('bosnia/2_conwall1', 'concrete', -395, -136, -116, 0, -90),
             ('bosnia/1_3_confloor_crack', 'concrete', -355, 714, -48, 90, -180)],
    'ger1': [('castle/dungeonwall_slimy', 'rock', 336, 264, 43, 0, 0),
             ('castle/dungeon_floor', 'rock', 289, 52, 40, 90, -180)],
}


def script(scenes):
    print('set scr_interface 0\nset crosshair 0')
    print('om_after t2 "cmd heretic;set cl_gun 0;set developer 0;set r_om_motionblur 0"')
    for j, (_, _, x, y, z, pitch, yaw) in enumerate(scenes):
        t = 2.3 + j*2
        print(f'om_after t{t:.1f} cmd omsetpos {round(x)} {round(y)} {round(z)-22} {round(yaw)} 0')
        p, a = radians(pitch), radians(yaw)
        for i, d in enumerate([-16, -8, 0, 8, 16, 8, 0, -8, -16] + [0]*7):
            at = f'om_after t{t+0.2+i/10:.1f}'
            power = 180 if i < 9 else [0, 100, 155, 210, 155, 100, 0][i-9]
            u, v, w = x+d*cos(p)*cos(a), y+d*cos(p)*sin(a), z-d*sin(p)
            print(f'{at} set r_om_pdlight_test "{power} 12 1 1 1"')
            print(f'{at} set om_fxview "{u:.2f} {v:.2f} {w:.2f} {pitch} {yaw} 0 1"')
            if i == 12:
                print(f'{at} r_om_material')
            print(f'{at} omshot m{j}{i:02d}')
    print('om_after t6.5 quit')


def check(scenes, runs, flat):
    log = (runs[1]/'log').read_text(errors='replace')
    for j, (texture, kind, *_) in enumerate(scenes):
        delta = []
        for i in range(16):
            frames = [str(run/'scrnshot'/f'm{j}{i:02d}.tga') for run in runs]
            a, b = [check_output(['magick', frame, '-crop', '192x144+192+90', '+repage',
                                  '-depth', '8', 'gray:-']) for frame in frames]
            assert len(a) == len(b) == 192*144
            delta.append(pstdev(x-y for x, y in zip(a, b)))
            if texture == 'castle/dungeonwall_slimy' and 11 <= i <= 13 and not flat:
                jumps = sum(abs(b[k]-b[k-1]) > 90 for k in range(1, len(b)) if k % 192)
                print('wet highlight', i, jumps)
                assert jumps < 35, 'fragmented wet highlight'
        print(texture, 'contrast', *(round(d, 2) for d in delta))
        if flat:
            assert max(delta) < 0.5, 'unexpected relief'
        else:
            assert re.search(re.escape(texture) + r'  material .*\n  class .*\n  relief ' + kind, log)
            assert fmean(delta[:9]) > 1 and delta[12] > 1, 'missing relief'
            assert abs(delta[9]-delta[15]) < 0.5, 'light did not settle'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('scene', choices=SCENES)
    parser.add_argument('--cfg', action='store_true')
    parser.add_argument('--flat', action='store_true')
    parser.add_argument('runs', type=Path, nargs='*')
    args = parser.parse_args()
    if args.cfg:
        script(SCENES[args.scene])
    else:
        assert len(args.runs) == 2
        check(SCENES[args.scene], args.runs, args.flat)
