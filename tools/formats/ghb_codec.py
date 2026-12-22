#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Ghoul node-transform codec (pure python, no numpy).

Implements SPEC-014 section 12 (packed node rotation words, decoder and
encoder) and section 13 (the 256-entry direction table, built exactly as
engine/src/common/header/om_geodesic.h OM_BuildDirs does), plus the word-1
position quantisation.  Used by ghb_write.py to re-encode animation tracks.

Matrix convention: 3x3 nested lists, row-major, matching the SPEC-011
row-vector layout (columns a, d, e in column-vector terms).
"""

import math
import struct

# ---------------------------------------------------------------- direction table

def _slerp(a, b, t):
    d = max(-1.0, min(1.0, a[0] * b[0] + a[1] * b[1] + a[2] * b[2]))
    w = math.acos(d)
    if w < 1e-12:
        return list(a)
    s = math.sin(w)
    k1 = math.sin((1.0 - t) * w)
    k2 = math.sin(t * w)
    return [(k1 * a[i] + k2 * b[i]) / s for i in range(3)]


def build_dirs():
    """256 unit vectors: the six axes then the 250 geodesic directions."""
    z = 1.0 / math.sqrt(5.0)
    r = 2.0 / math.sqrt(5.0)
    north = (0.0, 0.0, 1.0)
    south = (0.0, 0.0, -1.0)
    up = [[r * math.cos(math.radians(72.0 * k)), r * math.sin(math.radians(72.0 * k)), z] for k in range(5)]
    dn = [[r * math.cos(math.radians(72.0 * k + 36.0)), r * math.sin(math.radians(72.0 * k + 36.0)), -z]
          for k in range(5)]
    pts = [list(north), list(south)]
    band2 = [4, 0, 1, 2, 3]

    def seen(p):
        return any(abs(q[0] - p[0]) < 1e-6 and abs(q[1] - p[1]) < 1e-6 and abs(q[2] - p[2]) < 1e-6 for q in pts)

    for band in range(4):
        for f in range(5):
            k = band2[f] if band == 1 else f
            if band == 0:
                A, B, C = north, up[k], up[(k + 1) % 5]
            elif band == 1:
                A, B, C = up[(k + 1) % 5], dn[k], dn[(k + 1) % 5]
            elif band == 2:
                A, B, C = dn[k], up[(k + 1) % 5], up[k]
            else:
                A, B, C = south, dn[(k + 1) % 5], dn[k]
            for i in range(6):
                e1 = _slerp(A, B, i / 5.0)
                e2 = _slerp(A, C, i / 5.0)
                for j in range(i + 1):
                    p = _slerp(e1, e2, j / i) if i else list(A)
                    if len(pts) < 252 and not seen(p):
                        pts.append(p)
    dirs = [(1.0, 0.0, 0.0), (-1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, -1.0, 0.0), (0.0, 0.0, 1.0), (0.0, 0.0, -1.0)]
    dirs.extend(tuple(p) for p in pts[2:252])
    if len(dirs) != 256:
        raise ValueError('direction table has %d entries' % len(dirs))
    return dirs


# ---------------------------------------------------------------- vector helpers

def _cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def _dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def _norm(a):
    l = math.sqrt(_dot(a, a))
    if l <= 1e-10:
        return (0.0, 0.0, 0.0)
    return (a[0] / l, a[1] / l, a[2] / l)


_AXES = ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0))


def _twist_ref(t):
    """Decoder step 3: the largest |t x axis| among X, Y, Z (strictly larger replaces)."""
    best = _cross(t, _AXES[0])
    best_l = _dot(best, best)
    for ax in (_AXES[1], _AXES[2]):
        p = _cross(t, ax)
        l = _dot(p, p)
        if l > best_l:
            best, best_l = p, l
    return best


# ---------------------------------------------------------------- rotation codec

def decode_rot(w0, dirs):
    """Word 0 -> rotation as 3 rows (a, d, e) — SPEC-014 section 12 decoder."""
    t = dirs[w0 & 0xFF]
    q = ((w0 >> 8) & 15, (w0 >> 12) & 15, (w0 >> 16) & 15)
    c = [q[i] * 0.018666666 - 0.14 for i in range(3)]
    a = _norm((t[0] + c[0], t[1] + c[1], t[2] + c[2]))
    p = _twist_ref(t)
    b = _norm(_cross(p, a))
    cp = _norm(_cross(a, b))
    theta = ((w0 >> 20) & 2047) * (2.0 * math.pi / 2047)
    d = _norm(tuple(b[i] * math.cos(theta) + cp[i] * math.sin(theta) for i in range(3)))
    e = _cross(a, d)
    if w0 >> 31:
        e = (-e[0], -e[1], -e[2])
    e = _norm(e)
    return (a, d, e)


def encode_rot(cols, dirs):
    """Rotation as (col0, col1, col2) vectors -> word 0 — SPEC-014 section 12
    encoder.  Same shape decode_rot returns: the matrix columns."""
    col0 = _norm(cols[0])
    col1 = cols[1]
    col2 = cols[2]
    index = 0
    best = 0.0
    for i, t in enumerate(dirs):
        d = _dot(col0, t)
        if d > best:
            best = d
            index = i
    t = dirs[index]
    q = []
    for k in range(3):
        v = int(math.floor((col0[k] - t[k] + 0.14) * 53.57143 + 0.5))
        q.append(max(0, min(15, v)))
    # the corrected axis is recomputed exactly as the decoder does
    c = [q[i] * 0.018666666 - 0.14 for i in range(3)]
    a = _norm((t[0] + c[0], t[1] + c[1], t[2] + c[2]))
    p = _twist_ref(t)
    b = _norm(_cross(p, a))
    cp = _norm(_cross(a, b))
    ang = math.atan2(_dot(col1, cp), _dot(col1, b))
    if ang < 0:
        ang += 2.0 * math.pi
    roll = int(math.floor(ang * 2047 / (2.0 * math.pi)))
    roll = max(0, min(2047, roll))
    mirror = _dot(_norm(_cross(a, col1)), col2) < 0
    w0 = index | (q[0] << 8) | (q[1] << 12) | (q[2] << 16) | (roll << 20)
    if mirror:
        w0 |= 0x80000000
    return w0


# ---------------------------------------------------------------- position codec

def encode_pos(p, qofs, qinv):
    """Position -> the 22-bit packed word-1 payload (x 10, y 10, z 12 bits)."""
    w = 0
    for k, bits in ((0, 10), (1, 10), (2, 12)):
        q = int((p[k] - qofs[k]) / qinv[k]) if qinv[k] else 0
        q = max(0, min((1 << bits) - 1, q))
        w |= q << (0 if k == 0 else (10 if k == 1 else 20))
    return w


def decode_pos(w, qofs, qinv):
    return tuple(qofs[k] + (((w >> (0 if k == 0 else (10 if k == 1 else 20))) & ((1 << (10 if k < 2 else 12)) - 1)))
                 * qinv[k] for k in range(3))


# ---------------------------------------------------------------- self-test

def parse_lite(data):
    """Minimal pure-python part-A parse: sequences + node/mesh compressed
    xform records (enough for the codec test and the track writer)."""
    class R:
        def __init__(self, b):
            self.b, self.p = b, 12

        def u8(self):
            v = self.b[self.p]; self.p += 1; return v

        def u32(self):
            v = struct.unpack_from('<I', self.b, self.p)[0]; self.p += 4; return v

        def f32(self):
            v = struct.unpack_from('<f', self.b, self.p)[0]; self.p += 4; return v

        def fv(self, n):
            v = struct.unpack_from('<%df' % n, self.b, self.p); self.p += 4 * n; return list(v)

        def raw(self, n):
            v = self.b[self.p:self.p + n]; self.p += n; return v

        def s(self):
            n = self.u32(); return self.raw(n).decode('latin1')

    r = R(data)
    magic, size_a, size_b = struct.unpack_from('<3I', data, 0)
    assert magic == 0x198237FE, 'bad magic'
    assert r.u32() == 0x033FB1A3, 'bad tag'
    assert r.u32() == 74, 'bad version'
    r.u32()  # u0
    r.s()    # source
    frames = r.u32()
    seqs = []
    for _ in range(r.u32()):
        r.fv(3)
        r.f32()
        name = r.s()
        for _ in range(r.u32()):
            r.f32(); r.u32(); r.s(); r.s()
        first, count = r.u32(), r.u32()
        seqs.append({'name': name, 'first': first, 'count': count})

    def track(r, ncomp, mat=False):
        if r.u8():
            if mat:
                r.raw(68)
            else:
                r.raw(4 * max(1, ncomp))
            return None
        n = r.u32()
        if mat:
            r.raw(n * 68)
        else:
            r.raw(n * 4 * max(1, ncomp))
        return None

    for _ in range(r.u32()):  # materials (layout as ghb._material)
        r.s(); r.raw(6)
        for _ in range(r.u32()):  # slots
            r.s(); r.u32(); r.raw(4)
            if r.u8():
                r.u8()
            else:
                r.raw(r.u32())
            track(r, 0, mat=True)  # uv matrix
            r.u8()
        for n in (3, 3, 1, 1, 1, 1):
            track(r, n)
    r.raw(2)   # u_b
    r.fv(6)    # bbox
    assert r.u32() == 0x05DC159C, 'node marker'

    def node(r):
        d = {'name': r.s(), 'user': r.s()}
        if r.u8():
            r.u8()
        else:
            n = r.u32(); r.raw(((n + 31) // 32) * 4)
        r.raw(5)      # flags
        r.fv(3); r.fv(3)
        n = r.u32()
        if n:
            d['xform'] = {'compressed': True, 'frames': n, 'qscale': r.fv(3), 'qinv': r.fv(3),
                          'qofs': r.fv(3), 'data_offset': r.u32()}
        else:
            track(r, 0, mat=True)
        return d

    nodes = [node(r) for _ in range(r.u32())]
    assert r.u32() == 0x05DC159D, 'empty marker'
    assert r.u32() == 0, 'empty section'
    assert r.u32() == 0x05DC159E, 'mesh marker'
    meshes = []
    for _ in range(r.u32()):
        d = node(r)
        r.raw(2)
        r.fv(6)
        meshes.append(d)
    # geometry header (ghb._geometry), parsed sequentially
    g = {'u_m1': struct.unpack_from('<i', r.b, r.p)[0]}
    r.p += 4
    g['counts'] = [r.u32() for _ in range(13)]
    g['n_apos'] = g['counts'][9]
    g['n_anorm'] = g['counts'][11]
    g['offsets'] = [r.u32() for _ in range(9)]
    r.raw(2)          # u_b
    r.fv(6)           # bbox
    r.fv(3); r.fv(3); r.fv(3)  # vscale, vinv, center
    r.fv(3)           # u_q
    g['animated'] = r.u8()
    if g['animated']:
        g['n_apos2'] = r.u32()
        g['n_anorm2'] = r.u32()
        nf = r.u32()
        g['frame_chunk'] = [r.u32() for _ in range(nf)]
        g['vanim_size'] = r.u32()
        g['nodeanim_size'] = r.u32()
        g['chunks'] = []
        for _ in range(r.u32()):
            ch = {'first': r.u32(), 'count': r.u32(), 'scale': r.fv(3), 'offset': r.fv(3),
                  'bits': list(r.raw(3)), 'pos_offset': r.u32(), 'norm_offset': r.u32()}
            g['chunks'].append(ch)
    g['static_size'] = r.u32()
    g['static_offset'] = r.u32()
    assert r.u32() == 0x05DC159F, 'light marker'
    return {'size_a': size_a, 'frames': frames, 'sequences': seqs, 'nodes': nodes, 'meshes': meshes,
            'geometry': g}


if __name__ == '__main__':
    import sys
    sys.setrecursionlimit(10000)
    dirs = build_dirs()
    print('dirs:', len(dirs))
    with open(sys.argv[1] if len(sys.argv) > 1 else '/tmp/meso_player.ghb', 'rb') as f:
        data = f.read()
    m = parse_lite(data)
    print('frames: %d, sequences: %d, nodes: %d' % (m['frames'], len(m['sequences']), len(m['nodes'])))
    recs = [n for n in m['nodes'] if n.get('xform', {}).get('compressed')]
    print('compressed tracks:', len(recs))
    worst = 0.0
    same_bits = total = 0
    for rec in recs:
        x = rec['xform']
        off = m['size_a'] + x['data_offset']
        for fr in range(x['frames']):
            w0, w1 = struct.unpack_from('<2I', data, off + fr * 8)
            M = decode_rot(w0, dirs)
            w0b = encode_rot(M, dirs)
            M2 = decode_rot(w0b, dirs)
            err = max(abs(M[r][c] - M2[r][c]) for r in range(3) for c in range(3))
            worst = max(worst, err)
            total += 1
            if w0b == w0:
                same_bits += 1
    print('frames: %d, bit-identical re-encode: %d (%.1f%%), worst matrix drift %.5f'
          % (total, same_bits, 100.0 * same_bits / max(1, total), worst))
