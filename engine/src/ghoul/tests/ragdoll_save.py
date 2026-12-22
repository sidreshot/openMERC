#!/usr/bin/python3
"""Check single-actor campaign saves taken mid-fall and at rest, then loaded and unpaused."""
from pathlib import Path
import re, sys
from ragdoll_joints import poses


def check(path, falling):
    text = Path(path).read_text(errors='replace')
    assert not re.search(r'ERROR:|overflow|SnapPosition|Segmentation fault|\bnan\b', text, re.I)
    before, after = text.split('Loading game')
    assert 'ShutdownGame' in after and 'RD_BEGIN' not in after
    saved, _ = before.split('Saving game')
    assert ('RD_REST' not in saved) == falling
    assert before.count('RD_SP_DONE') == 1 and after.count('RD_SP_DONE') == int(falling)
    slot, = poses(saved)
    tick = max(poses(saved)[slot])
    ref = {k: v for k, v in poses(before)[slot].items() if k > tick}
    assert bool(ref) == falling and poses(after).get(slot, {}) == ref
    def draw(s):
        return [(float(t), float(z)) for t, z in re.findall(r'RD_DRAW -\d+ (\S+) frame \d+ head (\S+)', s)]
    first, resumed = draw(before), draw(after)
    assert resumed[-1][0] > resumed[0][0] + 2
    assert abs(resumed[0][1] - poses(saved)[slot][tick][12][2]) < 1
    assert len(resumed) > 4 and all(z == first[-1][1] for _, z in resumed[-4:])
    print(path, 'tick', tick, 'matching poses', len(ref), 'head', resumed[0][1], '->', resumed[-1][1])


if __name__ == '__main__':
    check(sys.argv[1], True)
    check(sys.argv[2], False)
