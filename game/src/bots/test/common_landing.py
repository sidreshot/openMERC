#!/usr/bin/python3
"""Upper landing after the second move in common_return.py (nycctf1).
Count runners on the room floor, not those still climbing inside R256.
With --flank, check the fourth fighter separately on the matched east
return (om_botdebug 8, g3_debug 1, common_spread and contact enabled).
With --wide, require two successive releases on that same return, not
just two path selections (second_file and wide_file also enabled).
With --release, also enable pocket and side_release. Check that the side
neighbour fills the vacated spot and the landing reaches its full target.
"""
import math
import re
import sys
from pathlib import Path

import common_horde
from common_contact import contacts


def check(path, flank=False, wide=False, release=False):
    text, impacts = contacts(path)
    if text.count('\nomsetpos ') != 2 or 'ShutdownGame' not in text or re.search(
            r'cratered|SnapPosition|ERROR:|too many pending', text):
        raise ValueError('invalid return run')
    prey = {round(float(t)*10): tuple(map(float, p.split())) for t, p in
            re.findall(r'CI_PREY ent 1 t (\S+) at \((.*?)\)', text)}
    if prey[600][0] < 600 or any(math.dist(prey[t], (0, 2176, 152)) > 2 for t in range(620, 801)):
        raise ValueError('expected east sprint and stationary upper target')
    tracks = common_horde.tracks(text)
    floor = {(e, round(float(t)*10)) for e, t in re.findall(
        r'CI_FEET ent (\d+) t (\S+) anim \S+ ground 1 floor 128\.', text)}
    upper = {t: set() for t in range(780, 801)}
    for e, rows in tracks.items():
        samples = {round(t*10): p for t, p in rows}
        for t in upper:
            x, y, z = samples[t]
            if y > 1880 and abs(z-152) <= 1 and (e, t) in floor and math.dist(samples[t], prey[t]) <= 256:
                upper[t].add(e)
    hits = [(e, round(t*10)) for e, rows in impacts.items() for t, distance, *_ in rows
            if 0 < distance <= 48.02]
    front = [len({e for e, at in hits if t-10 < at <= t}) for t in range(710, 801, 10)]
    held = set.intersection(*upper.values())
    print(path.parent.name, 'held t78-80', len(held), sorted(map(int, held)), 'attackers/s', front)
    if release:
        filled = []
        for e, t, peer in re.findall(r'CI_RELEASE ent (\d+) t (\S+) peer (\d+)', text):
            tick = round(float(t)*10)
            if not 620 <= tick <= 770 or e not in held or peer not in held:
                continue
            lead = {round(at*10): p for at, p in tracks[e]}
            follow = {round(at*10): p for at, p in tracks[peer]}
            if (math.dist(lead[tick], lead[tick+10]) >= 32 and
                    math.dist(follow[tick], follow[tick+10]) >= 24 and
                    math.dist(follow[tick+10], lead[tick]) <= 8):
                filled.append((e, peer, tick))
        print('side releases filled (runner, peer, tick)', filled)
        if not filled or len(held) < 18:
            return False
        flank = True
    if wide or release:
        blocked = [(e, round(float(t)*10), ahead) for e, t, ahead in re.findall(
            r'CI_BLOCK ent (\d+) t (\S+) ahead (\d+)', text)]
        releases = []
        for runner, at in re.findall(r'CI_WIDE ent (\d+) t (\S+)', text):
            tick = round(float(at)*10)
            if runner not in held or not 620 <= tick <= (780 if release else 770):
                continue
            samples = {round(t*10): p for t, p in tracks[runner]}
            if math.dist(samples[tick], samples[tick+10]) < 32:
                continue
            for e, t, ahead in blocked:
                if (ahead == runner and tick-2 <= t <= tick and e in held and
                        (e, tick) not in floor and (e, tick+10) in floor):
                    releases.append((tick, runner, e))
        print('landing releases (tick, runner, follower)', sorted(set(releases)))
        if release and not any(t < u <= t+20 for _, _, t in filled for u, _, _ in releases):
            return False
        if wide and not any(b == c and a != d and t < u <= t+15
                            for t, a, b in releases for u, c, d in releases):
            return False
        flank = True
    if flank:
        # A detour behind the first rank is not enough: the same runner
        # must hold contact, not alternate chase and attack every few ticks.
        turns = {e for e, t in re.findall(r'CI_SPREAD ent (\d+) t (\S+)', text) if 62 <= float(t) < 77}
        stable = held & turns
        for end in range(780, 801, 10):
            stable &= {e for e, at in hits if end-10 < at <= end}
        for e in list(stable):
            samples = {round(t*10): p for t, p in tracks[e]}
            if any(math.dist(samples[t], samples[780]) > 2 for t in upper):
                stable.remove(e)
        print('flankers', sorted(turns), 'sustained contact', sorted(stable))
        return len(tracks) == 50 and bool(stable) and min(front) >= 3 and min(front[-3:]) >= 4
    return len(tracks) == 50 and len(held) >= 18 and min(front) >= 3


if __name__ == '__main__':
    args = sys.argv[1:]
    flank = '--flank' in args
    wide = '--wide' in args
    release = '--release' in args
    paths = [Path(p) for p in args if p not in ('--flank', '--wide', '--release')]
    sys.exit(not (paths and all([check(p, flank, wide, release) for p in paths])))
