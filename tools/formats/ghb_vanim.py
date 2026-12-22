#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Vertex-animation graft: freeze chosen animated vertices over chosen
sequences, in place (the vanim block keeps its byte size, so no offset in
the file moves).

Why: the player bodies are vertex-animated (855 positions per frame) — the
visible arm swing of the stock run cycles lives in the vertex streams, not
in the node tracks.  Freezing the arm vertices kills the soldierly
arm-pump the owner keeps rejecting.

Usage: ghb_vanim.py IN.ghb OUT.ghb SEQ [SEQ ...]
Freezes every arm vertex (bicep/forearm/hand meshes) over the frame ranges
of the named sequences to their pose at each sequence's first frame.
"""

import struct
import sys

from ghb_codec import parse_lite

ARM_KEYS = ('BICEP', 'FOREARM', 'HAND', 'WRIST', 'ELBOW')


# ---------------------------------------------------------------- geometry

def parse_geometry(data, m):
    """The geometry block is parsed by parse_lite; nothing extra to do."""
    if not m['geometry'].get('animated'):
        return m['geometry']
    return m['geometry']


def static_tables(data, m):
    g = m['geometry']
    base = m['size_a'] + g['static_offset']
    o = g['offsets']

    def i16(a, b):
        return struct.unpack_from('<%dh' % ((b - a) // 2), data, base + a)

    def u32s(a, b):
        return struct.unpack_from('<%dI' % ((b - a) // 4), data, base + a)

    return {
        'groups': u32s(0, o[0]),
        'surf': i16(o[3], o[4]),
        'idx': i16(o[4], o[5]),
        'corner': i16(o[5], o[6]),
    }


def arm_apos(m, st):
    """Animated-position indices that belong to arm meshes."""
    names = [n['name'] for n in m['meshes']]
    arm_mesh = {i for i, n in enumerate(names) if any(k in n for k in ARM_KEYS)}
    corner = st['corner']
    idx = st['idx']
    surf = st['surf']
    out = set()
    nsurf = len(surf) // 3
    for si in range(nsurf):
        mesh, first, n = surf[si * 3], surf[si * 3 + 1], surf[si * 3 + 2]
        if mesh not in arm_mesh:
            continue
        i = first
        end = first + n
        while i < end:
            c = idx[i]
            i += 1
            if c == 0:
                break
            k = abs(c)
            for j in range(i, i + k):
                ci = idx[j]
                pi = corner[ci * 3]
                if pi >= 0:
                    out.add(pi)
            i += k
        if i < end:
            k = idx[i]
            i += 1
            for j in range(i, i + k):
                ci = idx[j]
                pi = corner[ci * 3]
                if pi >= 0:
                    out.add(pi)
            i += k
    return out


# ---------------------------------------------------------------- position streams

class Bits:
    def __init__(self, data):
        self.d = bytes(data) + b'\0' * 8
        self.p = 0

    def rd(self, n):
        if n == 0:
            return 0
        o = self.p >> 3
        v = (int.from_bytes(self.d[o:o + 6], 'little') >> (self.p & 7)) & ((1 << n) - 1)
        self.p += n
        return v


class BitWriter:
    def __init__(self):
        self.bits = []

    def wr(self, v, n):
        for i in range(n):
            self.bits.append((v >> i) & 1)

    def bytes(self):
        out = bytearray((len(self.bits) + 7) // 8)
        for i, b in enumerate(self.bits):
            if b:
                out[i >> 3] |= 1 << (i & 7)
        return bytes(out)

    def bitlen(self):
        return len(self.bits)


def _ref_bits(v):
    return 1 if v <= 1 else (v - 1).bit_length()


def decode_chunk(data, m, ci):
    """-> (q[frame][vertex][3], recs) absolute quantized positions plus the
    per-vertex record structure (mode/ref/mn) for faithful re-encoding."""
    g = m['geometry']
    ch = g['chunks'][ci]
    base = m['size_a'] + g['nodeanim_size']
    pos = data[base + ch['pos_offset']:base + ch['norm_offset']]
    nv = g['n_apos']
    nf = ch['count']
    q = [[[0, 0, 0] for _ in range(nv)] for _ in range(nf)]
    recs = []
    br = Bits(pos)
    if nf == 1:
        for v in range(nv):
            q[0][v] = [br.rd(ch['bits'][0]), br.rd(ch['bits'][1]), br.rd(ch['bits'][2])]
            recs.append({'mode': 0})
        return q, recs
    for v in range(nv):
        mode = br.rd(2)
        if mode == 0:
            w = [0, 0, 0]
            for a in range(3):
                q[0][v][a] = br.rd(ch['bits'][a])
                w[a] = br.rd(4)
            for f in range(1, nf):
                for a in range(3):
                    d = br.rd(w[a] + 1) - (1 << w[a]) if w[a] else 0
                    q[f][v][a] = q[f - 1][v][a] + d
            recs.append({'mode': 0})
        elif mode == 1:
            r = br.rd(_ref_bits(v))
            mbits = br.rd(4)
            w = [0, 0, 0]
            mn = [0, 0, 0]
            for a in range(3):
                w[a] = br.rd(4)
                if mbits:
                    x = br.rd(mbits + 1)
                    mag = x & ((1 << mbits) - 1)
                    mn[a] = -mag if x >> mbits else mag
            for f in range(nf):
                for a in range(3):
                    q[f][v][a] = q[f][r][a] + mn[a] + br.rd(w[a])
            recs.append({'mode': 1, 'ref': r, 'mbits': mbits, 'mn': mn})
        else:
            raise ValueError('mode %d chunk (unsupported)' % mode)
    return q, recs


def encode_chunk(q, recs, ch, frozen):
    """Re-encode the position stream; frozen vertices hold their (already
    edited) pose.  Non-frozen vertices keep their original record structure
    (mode 0 with recomputed widths, mode 1 with the same reference)."""
    nv = len(q[0])
    nf = len(q)
    bw = BitWriter()
    if nf == 1:
        for v in range(nv):
            for a in range(3):
                bw.wr(q[0][v][a], ch['bits'][a])
        return bw.bytes()
    for v in range(nv):
        rec = recs[v]
        demote = v in frozen or (rec['mode'] == 1 and rec['ref'] in frozen)
        if not demote and rec['mode'] == 1:
            r = rec['ref']
            # residuals against the (unchanged) reference track
            w = [0, 0, 0]
            for a in range(3):
                mx = 0
                for f in range(nf):
                    x = q[f][v][a] - q[f][r][a] - rec['mn'][a]
                    mx = max(mx, x)
                while (1 << w[a]) <= mx and w[a] < 15:
                    w[a] += 1
            bw.wr(1, 2)
            bw.wr(r, _ref_bits(v))
            bw.wr(rec['mbits'], 4)
            for a in range(3):
                bw.wr(w[a], 4)
                if rec['mbits']:
                    mn = rec['mn'][a]
                    bw.wr((1 if mn < 0 else 0) << rec['mbits'] | abs(mn), rec['mbits'] + 1)
            for f in range(nf):
                for a in range(3):
                    bw.wr(q[f][v][a] - q[f][r][a] - rec['mn'][a], w[a])
            continue
        # mode 0 (frozen or demoted): absolute first frame + delta widths
        w = [0, 0, 0]
        for a in range(3):
            md = 0
            for f in range(1, nf):
                d = q[f][v][a] - q[f - 1][v][a]
                md = max(md, abs(d), abs(d + 1) if d < 0 else 0)
            while (1 << w[a]) <= md and w[a] < 15:
                w[a] += 1
        bw.wr(0, 2)
        for a in range(3):
            bw.wr(q[0][v][a], ch['bits'][a])
            bw.wr(w[a], 4)
        for f in range(1, nf):
            for a in range(3):
                d = q[f][v][a] - q[f - 1][v][a]
                if w[a]:
                    bw.wr(d + (1 << w[a]), w[a] + 1)
    return bw.bytes()


# ---------------------------------------------------------------- driver

def freeze_arms(data, m, seq_names):
    g = m['geometry']
    if not g.get('animated'):
        raise ValueError('model is not vertex-animated')
    st = static_tables(data, m)
    frozen = arm_apos(m, st)
    seqs = {s['name'].lower(): s for s in m['sequences']}
    freeze_ranges = []
    for name in seq_names:
        s = seqs.get(name.lower())
        if not s:
            raise ValueError('no sequence %s' % name)
        freeze_ranges.append((s['first'], s['first'] + s['count'], s['name']))
    out = bytearray(data)
    base = m['size_a'] + g['nodeanim_size']
    report = []
    for ci, ch in enumerate(g['chunks']):
        hit = [r for r in freeze_ranges if r[0] < ch['first'] + ch['count'] and r[1] > ch['first']]
        if not hit:
            continue
        q, recs = decode_chunk(data, m, ci)
        nxt = g['chunks'][ci + 1]['pos_offset'] if ci + 1 < len(g['chunks']) else g['vanim_size']
        orig_size = ch['norm_offset'] - ch['pos_offset']
        # freeze the target frames in q
        for f0, f1, _ in hit:
            for f in range(max(f0, ch['first']), min(f1, ch['first'] + ch['count'])):
                lf = f - ch['first']
                src = f0 - ch['first']
                for v in frozen:
                    q[lf][v] = list(q[src][v])
        enc = encode_chunk(q, recs, ch, frozen)
        if len(enc) > orig_size:
            report.append('OVERFLOW chunk %d: %d > %d bytes (left unchanged)' % (ci, len(enc), orig_size))
            continue
        enc += b'\0' * (orig_size - len(enc))
        out[base + ch['pos_offset']:base + ch['norm_offset']] = enc
        report.append('chunk %d frames %d..%d: froze %d arm verts (%d -> %d bytes)'
                      % (ci, ch['first'], ch['first'] + ch['count'] - 1, len(frozen), orig_size, len(enc)))
    return bytes(out), report


if __name__ == '__main__':
    if len(sys.argv) < 4:
        print(__doc__)
        sys.exit(1)
    with open(sys.argv[1], 'rb') as f:
        data = f.read()
    m = parse_lite(data)
    parse_geometry(data, m)
    out, report = freeze_arms(data, m, sys.argv[3:])
    for line in report:
        print(line)
    with open(sys.argv[2], 'wb') as f:
        f.write(out)
    print('wrote %s (%d bytes)' % (sys.argv[2], len(out)))
