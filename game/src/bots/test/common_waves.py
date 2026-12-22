#!/usr/bin/python3
"""Check actual menu waves on dm/nycctf1, including the side spawns.

Run a fresh listen server with +set cheats 1 +set om_botdebug 4
+set om_survival_wave_pause 3 +om_after t10.7 'cmd heretic'
+om_after t15 'set om_survival_test_clear_zombies 1'
+om_after t23 'set om_survival_test_clear_zombies 1'
+om_after t55 quit +exec menus/om_survival_preview.cfg
and pass its stdout log(s). Use --upstairs to require the entire third
wave on the upper floor at the end. No survivor or zombie relocation.
Use --pursuit for the side queue after the first scream: all twelve must
retain the survivor and no one may repeat a failed climb from the same
spot. Check the same travel bound as common_floors.py (0.3 s samples).
Compare om_survival_common_share 0/1 without melee calls (rally 0).
"""
import argparse
import math
import re
import sys
from collections import defaultdict
from pathlib import Path


def check(path, upstairs=False, pursuit=False):
    text = Path(path).read_text(errors='replace')
    peaks = defaultdict(int)
    for count, wave in re.findall(r'CI_LIVE t [\d.]+ living (\d+) wave (\d+)', text):
        peaks[int(wave)] = max(peaks[int(wave)], int(count))
    # The same client numbers are re-used across waves; intermission can
    # also move every client to one point, which must not count as travel.
    wave3 = text.partition('Zombie Survive: wave 3 started, size 12')[2]
    wave3 = re.split(r'Zombie Survive: (?:ZOMBIE WINS|(?:test )?cleared wave 3|wave 3 cleared|wave 4 started)', wave3)[0]
    counts = re.findall(r'CI_LIVE t [\d.]+ living (\d+) wave 3 spawned (\d+)', wave3)
    full = 0
    for living, spawned in reversed(counts):
        if living != '12' or spawned != '12':
            break
        full += 1
    tracks = defaultdict(list)
    for ent, x, y, z in re.findall(r'CI_POS ent (\d+) t [\d.]+ at \(\s*(-?\d+)\s+(-?\d+)\s+(-?\d+)\)', wave3):
        tracks[int(ent)].append((int(x), int(y), int(z)))
    anchor = re.search(r'Zombie Survive: base anchor \((-?\d+) (-?\d+) (-?\d+)\)', text)
    base = tuple(map(int, anchor.groups())) if anchor else None
    stuck = {e: (a[0], a[-1]) for e, a in tracks.items()
             if not any(p[1] > 0 and math.dist(p, a[0]) >= 512 for p in a)}
    near = {e for e, a in tracks.items() if base and min(math.dist(p, base) for p in a) <= 384}
    below = {e: a[-1] for e, a in tracks.items() if a[-1][1] <= 1880 or abs(a[-1][2] - 152) > 18}
    if pursuit:
        locked, lost, repeats = set(), set(), set()
        failed = {}
        for ent, target in re.findall(r'CI_FRAME ent (\d+) [^\n]*? target (\d+)', wave3):
            if target == '1':
                locked.add(int(ent))
            elif int(ent) in locked:
                lost.add(int(ent))
        for ent, at, goal, length in re.findall(
                r'CI_NAV ent (\d+) t [\d.]+ from \(([^)]+)\) goal \(([^)]+)\) solid \d+ cells \d+ path (\d+)', wave3):
            if length != '0':
                failed.pop(ent, None)
            elif failed.get(ent) == (at, goal):
                repeats.add(int(ent))
            else:
                failed[ent] = (at, goal)
        jumps = {e for e, samples in tracks.items() if len(samples) < 10 or
                 any(math.dist(a, b) > 165 for a, b in zip(samples, samples[1:]))}
        print(path, 'locked', len(locked), 'lost', sorted(lost), 'repeated misses', sorted(repeats),
              'short or discontinuous tracks', sorted(jumps))
    print(path, 'peak living', dict(peaks), 'wave3 full samples', full,
          'tracked', len(tracks), 'stuck', stuck, 'within 384 of base', len(near),
          'not near', sorted(set(tracks) - near), 'not upstairs', below)
    return ([peaks[i] for i in (1, 2, 3)] == [3, 6, 12] and full >= 6 and
            (not pursuit or (locked == set(tracks) and not lost and not repeats and not jumps)) and
            (not upstairs or not below) and
            len(tracks) == len(near) == 12 and not stuck and 'ShutdownGame' in text and
            not any(msg in text for msg in ('no free client slot', 'Bad InitialSnapPosition',
                                             'EmergencySnapPosition', 'ERROR:')))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--upstairs', action='store_true')
    parser.add_argument('--pursuit', action='store_true')
    parser.add_argument('logs', nargs='+')
    args = parser.parse_args()
    sys.exit(not all([check(path, args.upstairs, args.pursuit) for path in args.logs]))
