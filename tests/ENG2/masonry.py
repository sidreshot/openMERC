#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare a matched walk and light sweep with stock, normal and parallax shading.

Pass the three fresh -user directories in that order. For --fallback pass
just stock and enabled. Requires ImageMagick. Print cfg with --cfg NAME
and append map dm/nycctf1 (brick), arm1 (blocks) or kos1 (street).
Use cheats, vid_maxfps 999, GL3 High, 576x324. Set deathmatch 1 for
dm/nycctf1, 0 for the single player maps. Shots use server time.
"""
import argparse
from pathlib import Path
from statistics import fmean, pstdev
from subprocess import check_output


def script(name):
    views = {'brick': ('-1672 654 98 90 0', '-1672 {} 120 0 90', 544, 12),
             'blocks': ('-816 -316 180 270 0', '-816 {} 176 0 270', -282, -6),
             'street': ('-300 -1598 -140 90 70', '-300 -1638 -125 {} 90', 34, 4)}
    pos, view, start, step = views[name]
    print('set con_notifytime 0\nset scr_interface 0\nset crosshair 0\nset sv_jumpcinematic 1')
    if name == 'brick':
        # Deathmatch uses wall time: exclude the welcome caption and variable shutter length.
        print('set scr_centertime -10\nom_after t2.1 set r_om_motionblur 0')
    print(f'om_after t2.0 "cmd heretic;cmd omsetpos {pos};set developer 0;set cl_gun 0;set r_om_fxheat 0"')
    print('om_after t2.2 "r_om_preset;r_om_masonry;r_om_microdetail;gl_detailtexturing;r_om_dlight_model"')
    for i in range(23):
        j = min(i, 22 - i)
        print(f'om_after t{2.6+i/10:.1f} set om_fxview "{view.format(start + j*step)} 0 0"')
        print(f'om_after t{2.6+i/10:.1f} omshot w{i:02d}')
    # Return to a nearby surface for the light sweep, not the fade-out distance.
    print(f'om_after t4.9 set om_fxview "{view.format(start + 7*step)} 0 0"')
    print('om_after t5.0 r_om_material')
    for i, strength in enumerate((0, 90, 180, 240, 180, 90, 0)):
        print(f'om_after t{5.2+i/10:.1f} set r_om_pdlight_test "{strength} 10 0.92 0.81 0.71"')
        print(f'om_after t{5.2+i/10:.1f} omshot l{i}')
    print('om_after t6.1 quit')


def sample(run, key):
    file = run / 'scrnshot' / (key + '.tga')
    pix = check_output(['magick', str(file), '-crop', '256x112+160+106', '+repage',
                        '-scale', '128x56!', '-depth', '8', 'gray:-'])
    assert len(pix) == 128 * 56, file
    return pix


def check(args):
    assert len(args.run) == (2 if args.fallback else 3)
    result = []
    for key in [f'w{i:02d}' for i in range(23)] + [f'l{i}' for i in range(7)]:
        pics = [sample(run, key) for run in args.run]
        diffs = [[y - x for x, y in zip(a, b)] for a, b in zip(pics, pics[1:])]
        values = [pstdev(d) for d in diffs]
        print(key, 'mean/contrast', *(f'{fmean(d):.2f}/{v:.2f}' for d, v in zip(diffs, values)))
        result.append(values)
    walk = [row[0] for row in result[:23]]
    if args.fallback:
        assert max(row[0] for row in result) < 1.5, 'changed fallback'
        return
    assert fmean(walk) > 1.5, 'no visible relief'
    assert result[26][0] > result[23][0] + 2, 'no response to the point light'
    assert max(row[1] for row in result) > 1, 'no parallax'
    assert abs(result[23][0] - result[-1][0]) < 2, 'light did not settle'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path, nargs='*')
    parser.add_argument('--cfg', choices=['brick', 'blocks', 'street'])
    parser.add_argument('--fallback', action='store_true')
    args = parser.parse_args()
    if args.cfg:
        script(args.cfg)
    else:
        check(args)
