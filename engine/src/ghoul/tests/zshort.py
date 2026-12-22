#!/usr/bin/python3
"""Both wrists across short slash -> idle -> next attack, SUDCTF1.
Use om_botdebug 7, zcombo, zready, zrecover, zshort, three close attackers.
"""
import math
import sys
from collections import defaultdict
from pathlib import Path


def check(path, sparse):
    text = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in text
    tracks = defaultdict(dict)
    for line in text.splitlines():
        if not line.startswith(('CI_COMBO ', 'CI_ZFREE ', 'CI_ZREST ')):
            continue
        kind, actor, hand, *s = line.split()
        if kind == 'CI_ZREST':
            t, _, target, x, y, z, _ = s
            clip = 'idle' if int(target) else 'lost'
            t = float(t)
            age = 0
        else:
            lead = kind == 'CI_COMBO'
            clip = 'left' if (hand == '0') == lead else 'right'
            play, age, x, y, z = s[int(lead):int(lead)+5]
            age = float(age)
            t = round(float(play) + age, 4)
        pos = tuple(map(float, (x, y, z)))
        assert all(map(math.isfinite, pos))
        sample = clip, age, pos
        assert tracks[actor, hand].setdefault(t, sample) == sample, line

    gaps = defaultdict(list)
    radius = []
    loaded = []
    for (actor, hand), track in tracks.items():
        times = sorted(track)
        start = None
        for a, b in zip(times, times[1:]):
            before, old, p = track[a]
            after, new, q = track[b]
            if before == 'left' and after == 'idle' and .18 <= old <= .35:
                start = a - old
                if b - a <= .0351:
                    gaps['exit', hand].append(math.dist(p, q))
            elif start is not None and after != 'idle':
                if before == 'idle' and after == 'right' and .75 <= b-start <= .94 and abs(new) <= .012 and b-a <= .0351:
                    gaps['entry', hand].append(math.dist(p, q))
                start = None
            if start is not None and after == 'idle' and hand == '1':
                if .32 < b-start < .44:
                    radius.append(math.hypot(*q))
                if .74 < b-start < .81:
                    loaded.append(-q[1])
    print(path, 'free wrist span min', round(min(radius, default=0), 3),
          'guard reach min', round(min(loaded, default=0), 3), 'samples', len(radius), len(loaded))
    assert radius and min(radius) > 14, 'compressed free arm during blend'
    assert loaded and min(loaded) > 6, 'hands dropped before repeat'
    if sparse:
        return
    print(path, 'samples/max step', {k: (len(v), round(max(v), 3)) for k, v in sorted(gaps.items())})
    assert len(gaps) == 4, 'need dense samples of both wrists at both seams'
    for (seam, hand), values in gaps.items():
        assert max(values) < (7 if seam == 'exit' else 4), (seam, hand, max(values))


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit('usage: zshort.py DENSE_LOG ...')
    sparse = sys.argv[1] == '--sparse'
    assert len(sys.argv) > 1 + sparse
    for name in sys.argv[1 + sparse:]:
        check(name, sparse)
