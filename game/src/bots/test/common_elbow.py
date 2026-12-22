#!/usr/bin/python3
"""Check return to the courtyard in common_floors.cfg (defense flags,
contact, g3_debug 1, om_botdebug 6; fire t10.9..11.5 for the corner jam).
Count actual short-range hits, not actors in the attack state.
For --slip enable riser, walk_ramp, wedge, rake and slip with split off.
Fire at t10.9..11.5 with vid_maxfps 30 to reproduce the wall queue.
"""
import argparse
import re
from pathlib import Path

from common_contact import contacts


def check(path, corner, slip=False):
    text, hits = contacts(path)
    back = text.rpartition('\nomsetpos 168.0 -96.0 40.0')[2]
    frames = re.findall(r'^CI_FRAME ent (\d+) state \w+ t (\S+) .* target 1$', back, re.M)
    actors = sorted({actor for actor, _ in frames})
    if back == text or len(actors) != 4 or max(float(t) for _, t in frames) < 54:
        raise ValueError('incomplete four-runner return')
    for actor in actors:
        late = [(t, gap) for t, gap, *_ in hits.get(actor, []) if 49 <= t <= 54]
        print(path.parent.name, actor, 'return hits', [(t, round(gap, 2)) for t, gap in late])
        if not late or late[0][0] > 49.91 or late[-1][0] < 53.09:
            raise ValueError(f'{actor}: missing sustained contact')
        if any(gap > 48.02 for _, gap in late):
            raise ValueError(f'{actor}: strike outside reach')
        if any(not .79 <= b[0] - a[0] <= .91 for a, b in zip(late, late[1:])):
            raise ValueError(f'{actor}: broken cadence')
    steps = re.findall(r'^CI_ELBOW ent (\d+) t (\S+) peer (\d+) gap (\S+)', back, re.M)
    if corner and len(steps) != 1:
        raise ValueError(f'expected one jam recovery, got {steps}')
    for actor, t, peer, gap in steps:
        follow = [(at, d) for at, d, *_ in hits[actor] if at > float(t)]
        if peer not in actors or actor == peer or float(gap) <= 48:
            raise ValueError(f'{actor}: invalid blocker or already in reach')
        if not follow or follow[0][0] - float(t) > .41 or follow[0][1] > 48.02:
            raise ValueError(f'{actor}: failed to close the gap after step')
    if slip:
        moves = re.findall(r'^CI_SLIP ent (\d+) t (\S+) at \((-?\d+) (-?\d+) (-?\d+)\)', back, re.M)
        if len(moves) != 1:
            raise ValueError(f'expected one wall step on return, got {moves}')
        actor, tick, x, y, z = moves[0]
        t = float(tick)
        positions = [(int(a), int(b), int(c)) for at, a, b, c in re.findall(
            rf'^CI_POS ent {actor} t (\S+) at \((-?\d+) (-?\d+) (-?\d+)\)', back, re.M)
            if t < float(at) <= t + .31]
        if not positions or positions[0][::2] != (int(x), int(z)) or not -18 <= positions[0][1] - int(y) <= -5:
            raise ValueError(f'{actor}: did not move along the wall')
        first = {}
        for e, at in re.findall(r'^CI_HIT ent (\d+) target 1 t (\S+)', back, re.M):
            first.setdefault(e, float(at))
        last = max(first, key=lambda e: first[e])
        if actor == last or not 0 < first[last] - t <= 1:
            raise ValueError(f'no new attacker after wall step at {t}: {first}')
        if not any(t < at <= t + .91 and gap <= 48.02 for at, gap, *_ in hits[actor]):
            raise ValueError(f'{actor}: step broke the swipe series')
        print(path.parent.name, 'wall step', actor, t, 'opened for', last, first[last])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--corner', action='store_true', help='require the actual corner jam, not an alternate route')
    parser.add_argument('--slip', action='store_true', help='require a wall step followed by a fourth attacker')
    parser.add_argument('logs', type=Path, nargs='+')
    args = parser.parse_args()
    for log in args.logs:
        check(log, args.corner, args.slip)
