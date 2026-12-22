#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Import Wooden Crate 01 by James Ray Cock (CC0, https://polyhaven.com/a/wooden_crate_01).

Extract the 1K glTF download and run tools/cargo_case.py SOURCE STAGING/base
with ImageMagick installed. Generates only models/cargo/{case.mesh,atlas.jpg}.
Enable om_survival_cargo_case 1 before map load on the Survival server.
"""
import argparse
import hashlib
import json
import struct
import subprocess
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('base', type=Path)
    args = parser.parse_args()

    # The import assumes this particular asset's untransformed, packed meshes.
    def source(suffix, digest):
        path = args.source / ('wooden_crate_01' + suffix)
        if not path.exists():
            path = args.source / 'textures' / path.name
        if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise ValueError(f'Unexpected version of {path}')
        return path

    gltf = source('_1k.gltf', 'fd9c6073acfc671e12b64666053f2805ae33aff5d3dbbcfe5c97c08c06644927')
    data = source('.bin', '85f381f8035f7a6f2f3b848640894c6d3333b261946dd8a338c0fe19e0bea21e').read_bytes()
    diffuse = source('_diff_1k.jpg', '16653f4abaf4c1d9bca94bde3bd8c54d0ea9a5298d1648abcf57de1f7ecc34cc')
    arm = source('_arm_1k.jpg', 'cd0b031c3924905e16ffd78ead062c2cc274148c4104d09635310097738b4679')
    model = json.loads(gltf.read_text())

    def stream(index, fmt):
        view = model['bufferViews'][model['accessors'][index]['bufferView']]
        start = view['byteOffset']
        return struct.iter_unpack('<' + fmt, data[start:start + view['byteLength']])

    vertices, indices = [], []
    for mesh in model['meshes']:
        part, = mesh['primitives']
        attr = part['attributes']
        base = len(vertices)
        for (x, y, z), (nx, ny, nz), (u, v) in zip(stream(attr['POSITION'], '3f'),
                                                  stream(attr['NORMAL'], '3f'),
                                                  stream(attr['TEXCOORD_0'], '2f')):
            # glTF +Y up, latch towards -Y in NYC. Fit the original Use bounds
            # (including rope handles) and keep the bottom flush with the floor.
            xyz = (73.25*x, 0.74 - 89.4*z, 50*y - 8.36)
            # AR01 has a single light channel. Soft overhead key and floor occlusion.
            key = max(0, 0.83*ny + 0.43*nz - 0.35*nx)
            light = (0.50 + 0.56*key) * min(1, 0.55 + 3.5*y)
            vertices.append(struct.pack('<3h2HBx', *(round(p*256) for p in xyz),
                                        round(u*65535), round(v*65535), round(light*128)))
        # The FX pass culls GL_FRONT; keep clockwise triangles.
        it = stream(part['indices'], 'H')
        for (a,), (b,), (c,) in zip(it, it, it):
            indices.append(struct.pack('<3H', base+a, base+c, base+b))

    out = args.base / 'models/cargo'
    out.mkdir(parents=True, exist_ok=True)
    # Bake contact detail into the diffuse map; no extra runtime texture units.
    subprocess.run(['convert', str(diffuse), '-modulate', '102,64,100',
                    '(', str(arm), '-channel', 'R', '-separate', '+channel',
                    '+level', '15%,100%', ')', '-compose', 'Multiply', '-composite',
                    '-unsharp', '0x1.4+0.8+0.02',
                    '-sampling-factor', '4:4:4', '-quality', '95', str(out / 'atlas.jpg')], check=True)
    header = struct.pack('<4sII', b'AR01', len(vertices), len(indices)*3)
    (out / 'case.mesh').write_bytes(header + b''.join(vertices) + b''.join(indices))
    print(out, len(vertices), 'vertices,', len(indices), 'triangles')


if __name__ == '__main__':
    main()
