#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""kos1 GL3 High, 576x324, fixedtime 50000, cheats 1. Append map kos1 to --cfg.
Compare the same approach and light pulse in r_om_masonry 0/2 profiles.
For --grain compare off, hard and soft runs from masonry_all.py (kos1).
"""
import argparse
from pathlib import Path
from statistics import fmean, pstdev
from subprocess import check_output


WALLS = [('mid', 112, -2760, -52, 90), ('bot', -224, -1632, -110, 180),
         ('top', -1281, -688, -39, 90)]


def script():
    print('set scr_interface 0\nset crosshair 0')
    print('om_after t2 "cmd heretic;set developer 0;set cl_gun 0;set r_om_motionblur 0"')
    print('om_after t2.1 "r_om_preset;r_om_masonry;r_om_masonry_all;r_om_brick_soft"')
    for j, (key, x, y, z, yaw) in enumerate(WALLS):
        for i, d in enumerate([120, 100, 80, 60, 40, 60, 80, 100, 120] + [60]*7):
            time = 2.4 + j*2 + i/10
            if i <= 9:
                a, b = (x+d, y) if yaw == 180 else (x, y-d)
                print(f'om_after t{time:.1f} set om_fxview "{a} {b} {z} 6 {yaw} 0 1"')
            if i >= 9:
                light = (0, 90, 160, 230, 160, 90, 0)[i-9]
                print(f'om_after t{time:.1f} set r_om_pdlight_test "{light} 10 1 1 1"')
            probe = 'r_om_material;' if i == 11 else ''
            print(f'om_after t{time:.1f} "{probe}omshot {key}{i:02d}"')
    print('om_after t8.4 quit')


def delta(a, b, key):
    paths = [str(u/'scrnshot'/(key+'.tga')) for u in (a, b)]
    data = check_output(['magick', *paths, '-crop', '240x112+168+106', '+repage',
                         '-scale', '120x56!', '-depth', '8', 'gray:-'])
    n = 120*56
    assert len(data) == 2*n
    return [y-x for x, y in zip(data[:n], data[n:])]


def check(off, on, fallback):
    errors = []
    log = (on/'log').read_text(errors='replace')
    for key, *_ in WALLS:
        assert f'bosnia/2_sewer{key}  material ' in log, key
        values = [pstdev(delta(off, on, f'{key}{i:02d}')) for i in range(16)]
        print(key, *(round(v, 2) for v in values))
        if fallback:
            assert max(values) < 1, key
        elif fmean(values[:9]) < 1 or values[12] < 2 or abs(values[9]-values[-1]) > 1:
            errors.append(key)
    assert not errors, ('missing relief or light did not settle', errors)
    if not fallback:
        assert log.count('  relief brick') == len(WALLS)


def grain(off, hard, soft):
    # High-frequency response of the added shading, not the underlying artwork.
    def score(run):
        values = []
        for i in range(13):
            d = delta(off, run, f'sewer{i:02d}')
            values.append(pstdev(d[j-1]-2*d[j]+d[j+1] for j in range(1, len(d)-1)
                                 if 0 < j % 120 < 119))
        return fmean(values)
    a, b = score(hard), score(soft)
    print('sewer relief grain', a, b)
    assert 0 < b < 0.8*a, 'rough brick or missing bump'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cfg', action='store_true')
    parser.add_argument('--fallback', action='store_true')
    parser.add_argument('--grain', action='store_true')
    parser.add_argument('runs', type=Path, nargs='*')
    args = parser.parse_args()
    if args.cfg:
        script()
    elif args.grain:
        grain(*args.runs)
    else:
        check(*args.runs, fallback=args.fallback)
