#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Print --cfg MAP (append map command), or compare three GL3 High profiles.

Run at 576x324, cheats 1, deathmatch 0 except on dm/nycctf1, fixedtime 50000
in SP. Compare r_om_masonry 0/1/2; --fallback for Low, GLES or missing pack.
"""
import argparse
from pathlib import Path
from statistics import fmean, pstdev
from subprocess import check_output


# Surface centre, camera yaw, floor or wall. Keep the player in the same PVS.
SCENES = {
    'sud1': [('brick', -72, -195, 101, 0, False), ('earth', 1082, -257, 0, 90, True),
             ('wood', 135, -298, 32, 90, True)],
    'ger1': [('grass', -359, -376, 248, 0, True), ('paving', 761, 146, 252, 90, True)],
    'irq2a': [('sand', -3259, 2788, -128, 0, True), ('clay', -2884, 2928, -88, 270, False)],
    'kos1': [('dirt', 139, -1444, -271, 90, True), ('sewer', -1173, -816, 67, 270, False)],
    'sib1': [('snow', 1392, -1608, 0, 0, True)],
    'dm/nycctf1': [('road', 689, 1764, 0, 90, True), ('block', -694, 1280, -72, 270, False),
                   ('metal', 675, 334, 89, 270, False)],
}


def script(name, short_walk=False):
    if any(row[0] == 'metal' for row in SCENES[name]):
        # Keep the original sheet-metal control flat in this suite.
        print('set r_om_metal_relief 0')
    print('set scr_centertime -10\nset con_notifytime 0\nset scr_interface 0\nset crosshair 0')
    print('om_after t2.0 "cmd heretic;set developer 0;set cl_gun 0;set r_om_fxheat 0;set r_om_snow 0;set r_om_motionblur 0"')
    print('om_after t2.1 "r_om_preset;r_om_microdetail;r_om_masonry;r_om_masonry_all"')
    for j, (key, x, y, z, yaw, floor) in enumerate(SCENES[name]):
        t = 2.2 + 2.4*j
        def eye(d):
            return x - (d if yaw == 0 else 0), y + (d if yaw == 270 else -d if yaw == 90 else 0), z + (54 if floor else 0)
        a, b, c = eye(52)
        print(f'om_after t{t:.1f} cmd omsetpos {a} {b} {c-22} {yaw} 0')
        # These two faces in irq2a are black without a lamp. Light the walk,
        # then switch it off for the same zero-to-peak-to-zero sweep.
        if name == 'irq2a':
            print(f'om_after t{t:.1f} set r_om_pdlight_test "210 10 1 1 1"')
        step = 5 if short_walk else 16
        walk = [34 + step*abs(i-6) for i in range(13)]
        for i, d in enumerate(walk + [48]*7):
            a, b, c = eye(d)
            pitch = 52 if floor else 14
            time = t + .3 + i/10
            light = (0, 100, 180, 240, 180, 100, 0)[i-13] if i >= 13 else 0
            if i <= 13:
                print(f'om_after t{time:.1f} set om_fxview "{a} {b} {c} {pitch} {yaw} 0 0"')
            if i > 13 or (i == 13 and name == 'irq2a'):
                print(f'om_after t{time:.1f} set r_om_pdlight_test "{light} 10 1 1 1"')
            probe = 'r_om_material;' if i == 15 else ''
            print(f'om_after t{time:.1f} "{probe}omshot {key}{i:02d}"')
    print(f'om_after t{time+.3:.1f} quit')


def check(runs, fallback):
    assert len(runs) == 3
    keys = sorted(p.stem[:-2] for p in (runs[0]/'scrnshot').glob('*00.tga'))
    assert keys in [sorted(row[0] for row in scene) for scene in SCENES.values()], keys
    errors = []
    for key in keys:
        values = []
        for i in range(20):
            paths = [str(run/'scrnshot'/f'{key}{i:02d}.tga') for run in runs]
            pixels = check_output(['magick', *paths, '-crop', '200x100+188+112', '+repage',
                                   '-scale', '100x50!', '-depth', '8', 'gray:-'])
            assert len(pixels) == 15000
            diffs = [[b-a for a, b in zip(pixels[k:k+5000], pixels[k+5000:k+10000])] for k in (0, 5000)]
            values.append([pstdev(d) for d in diffs])
            print(key, i, *(f'{v:.2f}' for v in values[-1]))
        walk = fmean(v[0] for v in values[:13])
        peak = max(v[1] for v in values)
        if fallback or key in ('wood', 'metal'):
            if max(map(max, values)) >= 1.5:
                errors.append((key, 'control changed'))
        elif walk < 1.5 or peak < 1 or abs(values[13][0]-values[19][0]) > 2:
            errors.append((key, 'check bump, parallax and light recovery', walk, peak))
    assert not errors, errors


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--cfg', choices=SCENES)
    p.add_argument('--fallback', action='store_true')
    p.add_argument('runs', nargs='*', type=Path)
    args = p.parse_args()
    if args.cfg:
        script(args.cfg)
    else:
        check(args.runs, args.fallback)
