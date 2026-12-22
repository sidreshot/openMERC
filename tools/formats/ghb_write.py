#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Ghoul animation graft writer: re-encode the node tracks of chosen
sequences of a stock .ghb with an extra local rotation, in place.

The file layout is unchanged (same frame counts, same offsets): only the
8-byte per-frame records of the picked nodes inside the picked sequences
are re-written.  Usage:

    ghb_write.py IN.ghb OUT.ghb SEQ NODE AXIS DEG [SEQ NODE AXIS DEG ...]

SEQ  — sequence name, case-insensitive (frame range from part A)
NODE — node name, case-insensitive (its compressed xform track)
AXIS — x | y | z (the node's local axis the delta rotates about)
DEG  — delta rotation in degrees (left-handed about the axis)

Example (raise both shoulders forward through the shamble):
    ghb_write.py meso_player.ghb omzom1.ghb \
        std_ashuffle_n_p_a ABOLT_SHOULDER_L x -60 \
        std_ashuffle_n_p_a ABOLT_SHOULDER_R x -60
"""

import math
import struct
import sys

from ghb_codec import build_dirs, decode_rot, encode_rot, parse_lite


def _mul_cols(a, b):
    """3x3 product A*B on column-tuples: column j of the result is A * b_j."""
    rows_a = ((a[0][0], a[1][0], a[2][0]), (a[0][1], a[1][1], a[2][1]), (a[0][2], a[1][2], a[2][2]))
    out = []
    for j in range(3):
        col = (b[0][j], b[1][j], b[2][j])
        out.append(tuple(sum(rows_a[r][k] * col[k] for k in range(3)) for r in range(3)))
    return tuple(out)


def _axis_rot(axis, deg):
    """Rotation about a local axis as a column-tuple."""
    a = math.radians(deg)
    c, s = math.cos(a), math.sin(a)
    if axis == 'x':
        return ((1, 0, 0), (0, c, s), (0, -s, c))
    if axis == 'y':
        return ((c, 0, -s), (0, 1, 0), (s, 0, c))
    if axis == 'z':
        return ((c, s, 0), (-s, c, 0), (0, 0, 1))
    raise ValueError('axis must be x, y or z')


def graft(data, edits, dirs):
    """Apply edits to the file bytes; return (bytes, report).

    Edit kinds:
      ('rot',   seq, node, axis, deg)   — add a local delta rotation
      ('freeze', seq, node)             — lock the node's rotation to its
                                          first-frame pose (kills arm swing)
    """
    m = parse_lite(data)
    seq_by_name = {s['name'].lower(): s for s in m['sequences']}
    node_by_name = {}
    for n in m['nodes'] + m.get('meshes', []):
        node_by_name.setdefault(n['name'].lower(), n)
    out = bytearray(data)
    report = []
    for edit in edits:
        kind = edit[0]
        seq_name, node_name = edit[1], edit[2]
        seq = seq_by_name.get(seq_name.lower())
        node = node_by_name.get(node_name.lower())
        if not seq or not node:
            report.append('MISSING %s / %s' % (seq_name, node_name))
            continue
        x = node.get('xform', {})
        if not x.get('compressed'):
            report.append('NOT-COMPRESSED %s' % node_name)
            continue
        off = m['size_a'] + x['data_offset']
        if kind == 'freeze':
            w0, _ = struct.unpack_from('<2I', out, off + seq['first'] * 8)
            frozen = decode_rot(w0, dirs)
            w0f = encode_rot(frozen, dirs)
            for fr in range(seq['first'], seq['first'] + seq['count']):
                w0, w1 = struct.unpack_from('<2I', out, off + fr * 8)
                struct.pack_into('<2I', out, off + fr * 8, w0f, w1)
            report.append('FROZEN %s %s on %d frames' % (seq['name'], node['name'], seq['count']))
            continue
        _, axis, deg = edit[0], edit[3], edit[4]
        delta = _axis_rot(axis, deg)
        for fr in range(seq['first'], seq['first'] + seq['count']):
            w0, w1 = struct.unpack_from('<2I', out, off + fr * 8)
            cols = decode_rot(w0, dirs)
            new = _mul_cols(delta, cols)
            w0b = encode_rot(new, dirs)
            struct.pack_into('<2I', out, off + fr * 8, w0b, w1)
        report.append('OK %s %s %+0.fdeg on %d frames' % (seq['name'], node['name'], deg, seq['count']))
    return bytes(out), report


if __name__ == '__main__':
    if len(sys.argv) < 7 or (len(sys.argv) - 3) % 4:
        print(__doc__)
        sys.exit(1)
    with open(sys.argv[1], 'rb') as f:
        data = f.read()
    edits = []
    args = sys.argv[3:]
    for i in range(0, len(args), 4):
        edits.append((args[i], args[i + 1], args[i + 2], float(args[i + 3])))
    dirs = build_dirs()
    out, report = graft(data, edits, dirs)
    for line in report:
        print(line)
    with open(sys.argv[2], 'wb') as f:
        f.write(out)
    print('wrote %s (%d bytes)' % (sys.argv[2], len(out)))
