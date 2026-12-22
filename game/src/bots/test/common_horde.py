#!/usr/bin/python3
"""Verify an uninterrupted live horde, not the cumulative number spawned.

For a stationary survivor in the upper starting room use --min-base 50
--min-upper 13 --min-recent 4 --hold 10 --both-flanks. Repeat the room-to-yard scenario
separately with common_rally.py; a packed doorway can block the return.
"""
import argparse
import math
import re
import sys
from collections import defaultdict
from pathlib import Path


def tracks(text):
    positions = defaultdict(list)
    for ent, t, x, y, z in re.findall(r'CI_POS ent (\d+) t ([\d.]+) at \(\s*(-?\d+)\s+(-?\d+)\s+(-?\d+)\)', text):
        positions[ent].append((float(t), (int(x), int(y), int(z))))
    return positions


def room_contacts(text, positions, hold):
    # Upper-room stress scene: count arrivals at the room's floor height
    # and a live front at the end, not every bot that once took a swing.
    upstairs = {e for e, seq in positions.items() if any(p[1] > 1880 and abs(p[2] - 152) <= 18
                                                       for _, p in seq)}
    end = max((seq[-1][0] for seq in positions.values()), default=0)
    recent = [set() for _ in range(hold)]
    flanks = [set() for _ in range(hold)]
    for e, t in re.findall(r'CI_HIT ent (\d+) target 1 t ([\d.]+)', text):
        t = float(t)
        age = max(0.0, end - t)
        if e not in upstairs or age > hold or positions[e][-1][0] < end - 0.5:
            continue
        # A swing on a different floor must not count just because its
        # owner ended the run upstairs. CI_POS samples every third tick.
        at, pos = min(positions[e], key=lambda row: abs(row[0] - t))
        if abs(at - t) <= 0.21 and abs(pos[2] - 152) <= 18 and math.dist(pos, (0, 2176, 152)) <= 120:
            index = max(0, math.ceil(age) - 1)
            recent[index].add(e)
            # The approach is from -Y. Count a flank only past the corner
            # of the survivor's hull, not two neighbours on its front face.
            if abs(pos[0]) >= 32 and abs(pos[1] - 2176) < 32:
                flanks[index].add('left' if pos[0] < 0 else 'right')
    return upstairs, min(map(len, recent)), min(map(len, flanks))


def room_front(text, positions, hold):
    upstairs, sustained, _ = room_contacts(text, positions, hold)
    return upstairs, sustained


def check(path, expected, attackers, front, min_base=0, min_upper=0, min_recent=0, hold=1, both_flanks=False):
    text = Path(path).read_text(errors='replace').split('Zombie Survive: ZOMBIE WINS')[0]
    positions = tracks(text)
    spans = [(float(t), int(n)) for t, n in re.findall(r'CI_LIVE t ([\d.]+) living (\d+)', text)]
    moved = sum(any(math.dist(p, seq[0][1]) >= 96 for _, p in seq) for seq in positions.values())
    anchor = re.search(r'Zombie Survive: base anchor \((-?\d+) (-?\d+) (-?\d+)\)', text)
    base = tuple(map(int, anchor.groups())) if anchor else None
    arrived = sum(any(math.dist(p, base) <= 384 for _, p in seq) for seq in positions.values()) if base else 0
    swings = set(re.findall(r'CI_HIT ent (\d+) target 1 ', text))
    upstairs, sustained, flanks = room_contacts(text, positions, hold)
    # A solid queue behind one attacker must not pass as a surround.
    contacts = {e for e, t in re.findall(r'CI_HIT ent (\d+) target 1 t ([\d.]+)', text)
                if e in positions and positions[e][-1][0] - 1 <= float(t)
                and math.dist(positions[e][-1][1], (168, 1566, 24)) <= 56}
    full = [t for t, n in spans if n == expected]
    active = min((sum(any(t - 0.5 <= at <= t for at, _ in seq) for seq in positions.values())
                  for t in full[1:]), default=0)
    print(path, 'peak', max((n for t, n in spans), default=0), 'tracked', len(positions),
          'upstairs', len(upstairs), 'recent upstairs', sustained, 'seconds', hold, 'min flanks', flanks,
          'moved>=96', moved, 'near base', arrived, 'swung', len(swings), 'yard front', len(contacts), 'full samples', len(full), 'min active', active,
          'free slot failures', text.count('no free client slot'), 'initial snaps', text.count('Bad InitialSnapPosition'),
          'emergency snaps', text.count('EmergencySnapPosition'))
    return (arrived >= min_base and len(upstairs) >= min_upper and sustained >= min_recent and
            (not both_flanks or flanks == 2) and
            len(full) >= 6 and all(n == expected for t, n in spans if t >= full[0]) and
            len(positions) == active == moved == expected and 'no free client slot' not in text and
            'Bad InitialSnapPosition' not in text and 'EmergencySnapPosition' not in text and
            'ERROR:' not in text and 'ShutdownGame' in text and len(swings) >= attackers and len(contacts) >= front)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--expected', type=int, default=50)
    parser.add_argument('--min-attackers', type=int, default=1)
    parser.add_argument('--min-base', type=int, default=0, help='distinct arrivals within 384 units of base')
    parser.add_argument('--min-upper', type=int, default=0, help='arrivals upstairs in the nycctf1 starting room')
    parser.add_argument('--min-recent', type=int, default=0, help='distinct upstairs attackers per second')
    parser.add_argument('--both-flanks', action='store_true', help='require left and right room hits every second')
    parser.add_argument('--hold', type=int, default=1, help='require --min-recent in each of the last N seconds')
    parser.add_argument('--min-yard-front', type=int, default=0, help='nearby attackers at end of common_horde.cfg')
    parser.add_argument('logs', nargs='+')
    args = parser.parse_args()
    if args.hold < 1:
        parser.error('--hold must be positive')
    sys.exit(not all([check(path, args.expected, args.min_attackers, args.min_yard_front, args.min_base,
                            args.min_upper, args.min_recent, args.hold, args.both_flanks) for path in args.logs]))
