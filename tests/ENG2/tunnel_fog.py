#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""tsr1, GL3 High/Low or GLES3, 800x450, fixedtime 50000, sv_jumpcinematic 1.
Run --cfg before map in three fresh profiles (stock, r_om_tunnelfog 1,
om_after t5.7 set gl_fogmode 2), then pass the three -user directories in that order.
"""
import argparse
from pathlib import Path
from statistics import mean
from subprocess import check_output


def script():
    print('set scr_centertime -10\nset con_notifytime 0')
    print('om_after t5.5 "cmd heretic;set cl_gun 0;set scr_interface 0;set crosshair 0;'
          'set r_om_motionblur 0;set developer 0;set r_om_hdr_adapt_strength 0"')
    print('om_after t5.6 cmd omsetpos 1120 750 -505 -90 0')
    print('om_after t5.9 "r_om_radialfog;gl_fogmode;r_om_fogpix;r_om_preset"')
    views = [(1130-24*i, -90) for i in range(26)]
    views += [(540+24*i, 90) for i in range(26)] + [(620, 90)]*6
    for i, (y, yaw) in enumerate(views):
        t = 6 + i/10
        if i == 53:
            print(f'om_after t{t:.1f} set r_om_tunnelfog 0')
        print(f'om_after t{t:.1f} set om_fxview "1120 {y} -477 1 {yaw} 0 0"')
        print(f'om_after t{t:.1f} omshot a{i:02}')
    print('om_after t12.1 quit')


def check(stock, fixed, clear):
    # Measure the red fog contribution over the left wall and down the track.
    for i in range(58):
        images = [check_output(['magick', p/'scrnshot'/f'a{i:02}.tga', '-scale', '160x90!',
                                '-channel', 'R', '-separate', '-depth', '8', 'gray:-'])
                  for p in (stock, fixed, clear)]
        assert all(len(im) == 160*90 for im in images)

        def lift(img, left, right, rows=range(35, 54)):
            return mean(img[j]-images[2][j] for y in rows
                        for j in range(y*160+left, y*160+right))

        old, new = [[lift(img, x, x+6) for x in (2, 54, 77)] for img in images[:2]]
        print(i, *[round(x, 2) for x in old+new])
        if 17 <= i <= 22:
            # The opaque fog used to dim the train on approach.
            assert old[2] < -12 and abs(new[2]) < abs(old[2])*.6, 'train obscured'
        if 27 <= i <= 31:
            # The left edge of the curtain crosses x=69..64. Measure adjacent
            # columns above the actor, not the contrast with his moving silhouette.
            def edge(img):
                line = [lift(img, x, x+1, range(31, 41)) for x in range(60, 71)]
                return max(abs(x-y) for x, y in zip(line, line[1:]))

            before, after = map(edge, images[:2])
            print('edge', i, round(before, 2), round(after, 2))
            assert before > 5 and after < min(3, before*.4), 'fog curtain'
            assert new[1] > old[1]+3 and new[0] < new[1], 'missing depth gradient'
            assert old[2]*.5 < new[2] < old[2]*1.2, 'distant fog lost or too strong'
        if i >= 55:
            assert max(abs(x-y) for x, y in zip(old, new)) < 1, 'reset failed'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cfg', action='store_true')
    parser.add_argument('runs', nargs='*', type=Path)
    args = parser.parse_args()
    if args.cfg:
        script()
    else:
        check(*args.runs)
