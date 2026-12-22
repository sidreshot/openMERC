#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""dm/nycctf1, 768x432 High, default FOV. Check a run dir containing log and scrnshot/.
Use om_survival_preview.cfg, fixedtime 33333, cl_gun 0. Set r_om_lmstitch_snap 1
before map load, r_om_ssao_skip_sky 1 for High. At t10.6 use cmd heretic,
at t10.7 cmd omsetpos 94 -185 37 -186 19 (cheats 1). From t11:
  mine00..17.tga: omshot at 100 ms intervals, om_fxview "-30 -204 28 17 143 0 0".
  floor0.jpg: screenshot at om_fxview "-590 1899 59 25 -295 0 0".
  ao.jpg: r_om_ssao_debug 1 at om_fxview "-180 1200 245 -42 150 0 0".
  skyclear.jpg: same, debug off and r_om_ssao 0. Requires ImageMagick.
Usage: nyc_render.py RUN [--no-ao] (Low or GLES: expect no AO even on the wall).
"""
import argparse
from pathlib import Path
from statistics import mean
import subprocess


def pixels(path, fmt='gray'):
    data = subprocess.check_output(['magick', str(path), '-depth', '8', fmt + ':-'])
    assert len(data) == 768 * 432 * (3 if fmt == 'rgb' else 1), path
    return data


def check(run, no_ao):
    shots = run / 'scrnshot'
    log = (run / 'log').read_text(errors='replace')
    assert 'OMMINE share plastids 5 mines 2 kept 3' in log and 'Shutting down input.' in log
    ok = 'GHOUL/CUSTOM/C4BLUE not found' not in log
    print('LM skin loaded:', ok)
    lamps = {(465, 238, 70): [], (280, 172, 23): []}
    for i in range(18):
        rgb = pixels(shots / ('mine%02d.tga' % i), 'rgb')
        for (x, y, radius), blue in lamps.items():
            blue.append(sum(rgb[k+2] > 100 and rgb[k+2] > rgb[k]+50
                            for row in range(y-radius, y+radius)
                            for k in range(3*(row*768+x-radius), 3*(row*768+x+radius), 3)))
    for (_, _, radius), blue in lamps.items():
        print('LM blue pixels:', blue)
        lit = [n > radius for n in blue]
        ok &= sum(a and not b for a, b in zip(lit, lit[1:])) >= 2
    # The same asphalt on either side of the BSP cut. Average out the grain.
    floor = pixels(shots / 'floor0.jpg')
    def side(sign):
        return mean(floor[768*y + round(298 + (y-206)*0.424) + sign*d]
                    for y in range(215, 330) for d in range(3, 8))
    left, right = side(-1), side(1)
    print('floor luma:', round(left, 2), round(right, 2))
    ok &= min(left, right) > 4 and abs(left-right) < 4
    # In AO debug the uncovered portal must still show the sky, not a grey box.
    ao, clear = (pixels(shots / (name + '.jpg')) for name in ('ao', 'skyclear'))
    def error(x0, y0):
        return mean(abs(ao[y*768+x] - clear[y*768+x])
                    for y in range(y0, y0+50) for x in range(x0, x0+100))
    sky, wall = error(220, 150), error(610, 300)
    print('AO debug vs off, sky / wall:', round(sky, 2), round(wall, 2))
    return ok and sky < 10 and (wall < 10 if no_ao else wall > 40)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    parser.add_argument('--no-ao', action='store_true')
    args = parser.parse_args()
    raise SystemExit(0 if check(args.run, args.no_ao) else 1)
