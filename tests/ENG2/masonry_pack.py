#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check the standalone PACK, without loading any game data."""
import struct
import sys
from pathlib import Path


def check(path):
    assert path.is_file(), 'missing material pack'
    data = path.read_bytes()
    magic, off, size = struct.unpack_from('<4sii', data)
    assert magic == b'PACK' and size == 64 and off + size == len(data)
    name, start, length = struct.unpack_from('<56sii', data, off)
    assert name.rstrip(b'\0') == b'materials/masonry.omr' and start == 12 and start + length == off
    blob = data[start:off]
    count = blob[4]
    assert blob[:4] == b'OMR1' and 1 <= count <= 32
    area = 256 * 256
    assert len(blob) == 5 + count * (64 + 4 * area)
    names = set()
    for i in range(count):
        key = blob[5+i*64:5+(i+1)*64].rstrip(b'\0').decode('ascii')
        assert key not in names and key == key.lower() and len(key) < 64
        names.add(key)
        p = 5 + count*64 + i*4*area
        u, v, h, rough = [blob[p+c:p+area*4:4] for c in range(4)]
        assert all(min(c) < 128 < max(c) for c in (u, v)), 'flat normal channel'
        assert min(h) < 50 and max(h) > 190 and max(rough) - min(rough) > 24
        # Normals point downhill, including across both wrap seams.
        for j in range(area):
            x, y = j % 256, j // 256
            dx = h[y*256+(x-1)%256] - h[y*256+(x+1)%256]
            dy = h[(j-256)%area] - h[(j+256)%area]
            assert (u[j]-128)*dx >= 0 and (v[j]-128)*dy >= 0
        print(key, 'height', min(h), max(h), 'roughness', min(rough), max(rough))
    assert {'subway/3_redbrick', 'armory/3_redbrick', 'armory/3_cobble', 'bosnia/1_3_cobbledark'} <= names


if __name__ == '__main__':
    check(Path(sys.argv[1]))
