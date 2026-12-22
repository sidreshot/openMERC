#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""GL3 High, fixedtime 50000, sv_jumpcinematic 1, 800x450. Run --cfg MAP
before map with r_om_air_env 0 and 1, then pass MAP and both -user dirs.
The last frames switch back to the original placement without a map reload.
"""
import argparse
from pathlib import Path
import re
from statistics import fmean
from subprocess import check_output


def script(metro):
    print('set r_om_air_auto 2\nset scr_centertime -10\nset con_notifytime 0')
    print('om_after t5.5 "cmd heretic;set cl_gun 0;set scr_interface 0;set crosshair 0;'
          'set r_om_motionblur 0;set developer 0"')
    if metro:
        views = [(2240, 2650-9*i, -287, 9, -90) for i in range(24)]
        views += [(1120, 2540+10*i, -490, 6, 90) for i in range(24)]
    else:
        print('om_after t5.6 cmd omsetpos 675 398 77 -105 9')
        views = [(560+5*i, 1727, 62, 10, 0) for i in range(24)]
        views += [(690, 1610+9*i, 52, 7, 35) for i in range(24)]
    for i, view in enumerate(views + [views[0]]*6):
        t = 6 + i/10
        if i == 49:
            print(f'om_after t{t:.1f} set r_om_air_env 0')
        print(f'om_after t{t:.1f} set om_fxview "' + ' '.join(map(str, view)) + ' 0 0"')
        print(f'om_after t{t:.1f} omshot a{i:02}')
    print('om_after t11.8 quit')


def check(metro, before, after):
    def scans(run):
        text = (run/'log').read_text(errors='replace')
        return re.findall(r'OMAIR maps/\S+ cellar (\d+) alley (\d+) lamp (\d+) pane (\d+)', text)

    old, new = scans(before), scans(after)
    print('placement:', old, new)
    assert old and new and int(old[0][1]) > 0 and new[0][1] == '0'
    if metro:
        assert 0 < int(new[0][0]) < int(old[0][0])
    else:
        assert new[0][0] == '0'
    assert new[0][2:] == old[0][2:] and int(new[0][2]) > 0
    assert new[-1] == old[0]
    for i in range(54):
        a, b = [check_output(['magick', run/'scrnshot'/f'a{i:02}.tga', '-scale',
                              '160x90!', '-depth', '8', 'gray:-']) for run in (before, after)]
        # Animated film grain can differ even between control runs. Check the
        # signed lift on the ground, not byte identity or absolute noise.
        ground = fmean(a[50*160:]) - fmean(b[50*160:])
        lift = fmean(a) - fmean(b)
        print(i, round(lift, 4), round(ground, 4))
        if not metro and i < 48:
            assert ground > 2, 'asphalt still hazy'
        if metro and (i < 6 or 42 <= i < 48):
            assert lift > 0.1, 'missing hall or tunnel comparison'
        if i >= 51:
            assert abs(ground) < 0.05 and abs(lift) < 0.05, 'air left after reset'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cfg', action='store_true')
    parser.add_argument('map', choices=('tsr1', 'dm/nycctf1'))
    parser.add_argument('runs', nargs='*', type=Path)
    args = parser.parse_args()
    if args.cfg:
        script(args.map == 'tsr1')
    else:
        check(args.map == 'tsr1', *args.runs)
