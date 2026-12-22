#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build the optional openMERC masonry pack. No source images or game data.

Profiles in a repeating 256-unit square. Courses are (start, head joints);
fieldstones are (centre, half axes, tilt). Only the broad layout is fitted
by eye in the game. All contours, chips, grain and normals are procedural.
"""
import math
from pathlib import Path
import random
import sys
import tempfile

import mkpak

N = 256
BRICK = [(0, (28, 65, 121, 156, 203, 239)), (29, (23, 105, 139, 216)),
         (63, (0, 45, 75, 111, 152, 196)), (94, (22, 69, 127, 220)),
         (128, (0, 53, 109, 137, 180, 231)), (155, (0, 27, 80, 125, 181, 207)),
         (195, (13, 60, 106, 140, 183, 233)), (221, (0, 37, 74, 118, 163, 202))]
BLOCK = [(0, (0, 23, 51, 87, 106, 132, 162, 186, 218, 239)),
         (28, (15, 42, 73, 100, 138, 174, 207, 235)),
         (60, (5, 41, 65, 92, 111, 144, 171, 193, 214)),
         (94, (0, 20, 45, 74, 99, 123, 146, 176, 205, 230)),
         (127, (0, 25, 56, 80, 105, 134, 162, 187, 214, 240)),
         (155, (12, 43, 70, 99, 135, 175, 204, 234)),
         (188, (0, 38, 65, 92, 112, 144, 170, 192, 214)),
         (220, (0, 19, 44, 73, 97, 124, 147, 174, 205, 231))]
STONES = [(5, 109, 39, 26, -.64), (18, 159, 18, 15, -.8), (46, 177, 37, 22, -.81),
          (82, 124, 40, 23, .56), (96, 30, 60, 22, -.8), (124, 72, 29, 18, -.83),
          (173, 120, 52, 30, -.41), (127, 170, 22, 18, -.6), (168, 191, 50, 24, -.76),
          (226, 155, 23, 17, -.84), (227, 73, 38, 16, .12), (235, 218, 39, 28, -.76),
          (86, 214, 37, 13, -.54), (104, 245, 47, 18, .3), (185, 22, 44, 21, -.7),
          (231, 28, 28, 19, -.55), (24, 28, 36, 22, -.88), (32, 238, 32, 14, -.91),
          (168, 63, 17, 13, -.61), (40, 78, 15, 11, -.8)]


def noise(rng, cells):
    grid = [[rng.uniform(-1, 1) for _ in range(cells)] for _ in range(cells)]
    def sample(x, y):
        i, u = divmod(x * cells / N, 1)
        j, v = divmod(y * cells / N, 1)
        a, b = grid[int(j)], grid[(int(j)+1) % cells]
        i, k = int(i), (int(i)+1) % cells
        return ((1-u)*a[i]+u*a[k])*(1-v) + ((1-u)*b[i]+u*b[k])*v
    return sample


def course(rows, x, y):
    y %= N
    i = max(i for i, (start, _) in enumerate(rows) if start <= y)
    start, joints = rows[i]
    end = rows[i+1][0] if i+1 < len(rows) else N
    dy = min(y-start, end-y)
    dx = min(abs((x-j+128) % N - 128) for j in joints)
    # Rounded shoulders and a narrow flat strip of mortar.
    d = min(dx, dy) - max(0, 5-abs(dx-dy))**2 / 20
    return math.sqrt(min(1, max(0, (d-1)/6))) * .7 + .17*min(1, max(d, 0)/13)


def pave():
    h = [0.] * (N*N)
    for x, y, a, b, tilt in STONES:
        c, s = math.cos(tilt), math.sin(tilt)
        for j in range(-a, a+1):
            for i in range(-a, a+1):
                u, v = (i*c+j*s)/a, (j*c-i*s)/b
                r = abs(u)**2.5 + abs(v)**2.5
                if r < 1:
                    k = ((y+j) % N)*N + (x+i) % N
                    h[k] = max(h[k], .91*(1-r)**.38)
    return h


def tile(rows, seed):
    rng = random.Random(seed)
    a, b, chips = [noise(rng, n) for n in (12, 20, 64)]
    stones = [] if rows else pave()
    h, rough = bytearray(), bytearray()
    for y in range(N):
        for x in range(N):
            g = chips(x, y)
            u, v = x+2*a(x, y)+g, y+2*b(x, y)+g
            z = course(rows, u, v) if rows else stones[(round(v) % N)*N+round(u) % N]
            z = .07 + .9*z + .055*g + .06*a(x, y) + .025*rng.uniform(-1, 1)
            h.append(round(255*min(1, max(0, z))))
            rough.append(round(225-65*z+18*g))
    out = bytearray()
    for i, z in enumerate(h):
        x, y = i % N, i // N
        dx = (h[y*N+(x-1)%N] - h[y*N+(x+1)%N])/100
        dy = (h[i-N] - h[(i+N) % len(h)])/100
        k = 127/math.sqrt(1+dx*dx+dy*dy)
        out.extend((128+round(k*dx), 128+round(k*dy), z, rough[i]))
    return out


def build(path):
    brick = tile(BRICK, 11)
    maps = {'subway/3_redbrick': brick, 'armory/3_redbrick': brick,
            'armory/3_cobble': tile(BLOCK, 19), 'bosnia/1_3_cobbledark': tile(None, 23)}
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp) / 'materials'
        folder.mkdir()
        with (folder / 'masonry.omr').open('wb') as f:
            f.write(b'OMR1' + bytes([len(maps)]))
            for name in maps:
                f.write(name.encode('ascii').ljust(64, b'\0'))
            for pixels in maps.values():
                f.write(pixels)
        return mkpak.main([tmp, path])


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit('usage: masonry.py <output/om_materials.pak>')
    sys.exit(build(sys.argv[1]))
