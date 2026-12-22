#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""tsr1, 576x324, fixedtime 50000, cheats 1. Compare --cfg with joints 0/1,
High, masonry 2. For --brick use the two masonry.py brick runs at mode 2.
"""
import sys
from pathlib import Path
from statistics import fmean, pstdev
from subprocess import check_output

WALLS = [('tile', -632, 1435, -16, 180), ('tile_big', 1688, 2338, -366, 180),
         ('bathroom_men', 1464, 1552, -184, 90)]


def script():
    print('set scr_interface 0\nset crosshair 0')
    print('om_after t2 "cmd heretic;set cl_gun 0;set developer 0;set r_om_motionblur 0"')
    print('om_after t2.1 "r_om_preset;r_om_masonry;r_om_joints"')
    for j, (_, x, y, z, yaw) in enumerate(WALLS):
        t = 2.4 + 2*j
        a, b = (x+68, y) if yaw == 180 else (x, y-68)
        print(f'om_after t{t-.2:.1f} cmd omsetpos {a} {b} {z-22} {yaw} 0')
        for i, d in enumerate([80, 68, 56, 44, 32, 44, 56, 68, 80] + [52]*7):
            a, b = (x+d, y) if yaw == 180 else (x, y-d)
            at = f'om_after t{t+i/10:.1f}'
            print(f'{at} set om_fxview "{a} {b} {z} 0 {yaw} 0 1"')
            if i >= 9:
                light = (0, 70, 120, 170, 120, 70, 0)[i-9]
                print(f'{at} set r_om_pdlight_test "{light} 10 1 1 1"')
            probe = 'r_om_material;' if i == 11 else ''
            print(f'{at} "{probe}omshot j{j}{i:02d}"')
    print('om_after t8.4 quit')


def pixels(folder, frame):
    return check_output(['magick', str(folder/'scrnshot'/(frame+'.tga')),
                         '-crop', '240x112+168+106', '+repage', '-depth', '8', 'gray:-'])


def tiles(old, new):
    log = (new/'log').read_text(errors='replace')
    for j, (key, *_) in enumerate(WALLS):
        assert f'subway/1_{key}  material ' in log, key
        values = []
        for i in range(16):
            a, b = (pixels(run, f'j{j}{i:02d}') for run in (old, new))
            values.append(pstdev(y-x for x, y in zip(a, b)))
        print(key, *(round(v, 2) for v in values))
        assert fmean(values[:9]) > 1 and values[12] > 2, key
        assert abs(values[9]-values[15]) < 1, key
    assert log.count('  relief tile') == len(WALLS)


def brick(old, new):
    for frame in ('l0', 'l3', 'l6'):
        scores = []
        for run in (old, new):
            p = pixels(run, frame)
            scores.append(pstdev(p[i-1]-2*p[i]+p[i+1] for i in range(1, len(p)-1)
                                 if 0 < i % 240 < 239))
        print(frame, 'image grain', *scores)
        assert 0 < scores[1] < .8*scores[0]


if __name__ == '__main__':
    if sys.argv[1] == '--cfg':
        script()
    elif sys.argv[1] == '--brick':
        brick(*map(Path, sys.argv[2:]))
    else:
        tiles(*map(Path, sys.argv[1:]))
