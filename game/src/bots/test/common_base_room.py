#!/usr/bin/python3
"""Check a fresh Assault first wave at the untouched team spawn.

Use +set om_botdebug 5 +set cheats 1 +om_after t10.7 'cmd heretic'
+om_after t65 quit before the profile; substitute map dm/jpnctf1 for
its final map. For --damage omit cheats and heretic. Never force a target.
For --fallback use dm/sudctf1 with om_survival_common_base_fallback 1.
For --lower use dm/gerctf1 with om_survival_common_lower_room 1 and
om_survival_common_slope_elbow 1. For the full wave use om_botdebug 7
(per-tick positions, including the long fall), g3_debug 1 and t69 quit.
Add --bridge with om_survival_common_weave_guard 1 to check the upper crossing.
For --march use dm/sudctf2, om_botdebug 7, om_survival_common_long_march 1
and t90 quit. This checks the approach only; omit --march to test contact.
For --gallery add om_survival_common_gallery 1 and g3_debug 1, t110 quit.
With --fallback or --gallery add --ladder-pose and om_botdebug 7 to check
the airborne ascent below the lip and release on landing. Use
om_survival_common_ladder_hold 1 for a follower blocked on the rungs.
For --column use sudctf1, om_survival_test_zombies 12, om_botdebug 7,
base_fallback and om_survival_common_ladder_approach 1, god mode, t55 quit.
For the bridge turn repeat --column with om_survival_common_drop_turn 1
and om_survival_test_player_spot "672 -15 -103 180" before loading the map.
For the inherited ladder also enable om_survival_common_ladder_{chase,lane,carry}
and repeat at the 608 -15 -103 team spawn.
Repeat both starts with om_survival_common_rear_rank 1, partial and spread
enabled. Keep recording through t55 so a late oscillation is visible.
For --column --shoulder use the 672 start, GL3 High, cap 30, rendering
from t39 to t44 and om_survival_common_shoulder 1. Check the actual pass.
For --reengage use the same eastern setup with the additional command
om_after t46 "cmd omsetpos 384 -64 -103 0 0" after the crowd settles.
"""
import argparse
import math
import re
from pathlib import Path


def check(path, damage, fallback=False, lower=False, bridge=False, march=False, gallery=False, ladder_pose=False, column=False, reengage=False, shoulder=False):
    assert not shoulder or (column and not reengage), 'use --column with --shoulder'
    text = path.read_text(errors='replace')
    live = text.partition('Zombie Survive: ZOMBIE WINS')[0]
    server = re.search(r'SpawnServer: dm/(\w+)', live)
    spawn = re.search(r'player 1 team 2 spawn \(([^)]+)\)', live)
    assert server and spawn, 'missing level or team spawn'
    name = server[1]
    base = tuple(map(int, spawn[1].split()))
    tracks = {}
    for ent, t, point in re.findall(r'CI_POS ent (\d+) t ([\d.]+) at \(([^)]+)\)', live):
        tracks.setdefault(ent, []).append((float(t), tuple(map(int, point.split()))))
    hits = {}
    for ent, t, amount in re.findall(r'CI_HIT ent (\d+) target 1 t ([\d.]+) damage (\d+)', live):
        if not damage or int(amount) > 0:
            hits.setdefault(ent, float(t))
    print(path, name, 'spawn', base, 'first hits', hits, 'missing', sorted(tracks.keys() - hits.keys()))
    assert 'ShutdownGame' in text and not re.search(r'ERROR:|SnapPosition|overflow|Segmentation fault', text)
    if not reengage:
        assert 'omsetpos ' not in text
    if column or reengage:
        assert not (damage or fallback or lower or bridge or march or gallery or ladder_pose)
        assert name == 'sudctf1' and 'godmode ON' in live and live == text
        assert 'living 12 wave 1 spawned 12' in live and len(tracks) == 12
        # Check the bridge separately from the queue. Only time runners
        # entering this bend; other approaches need not take this route.
        crossings = {}
        for ent, track in tracks.items():
            start = next((t for t, (x, y, z) in track if -105 < x < -45 and
                          -550 < y < -440 and abs(z + 195) < 18), None)
            if start is not None:
                crossings[ent] = next((round(t - start, 2) for t, (x, y, z) in track
                                       if t > start and x >= 0 and y > -416 and z > -280), math.inf)
        print('bridge seconds', crossings)
        assert crossings and max(crossings.values()) <= 3, 'stalled or fell at bridge turn'
        # Distinguish a fall back to the queue from a crowded landing.
        carried = {}
        for ent, stamp in re.findall(r'CI_RUNG_CARRY ent (\d+) t ([\d.]+)', live):
            carried.setdefault(ent, float(stamp))
        for ent, start in carried.items():
            ascent = [(t, x, z) for t, (x, _, z) in tracks[ent] if t >= start]
            top = next((t for t, x, z in ascent if x > 330 and abs(z - base[2]) < 4), math.inf)
            assert top <= 55 and all(z > -181 for t, _, z in ascent if start < t < top), (
                ent, 'lost ladder after carry', start, top)
        print('ladder carry', carried)
        exits = {}
        for ent, track in tracks.items():
            ladder = re.search(rf'CI_LADDER ent {ent} t ([\d.]+) ', live)
            assert min(p[2] for t, p in track) > -280, f'{ent} overshot the ramp into the pit'
            assert ladder, f'{ent} missed ladder'
            assert all(round(u - t, 2) == .1 and math.dist(p, q) <= 64
                       for (t, p), (u, q) in zip(track, track[1:])), f'{ent} movement gap'
            exits[ent] = next((t for t, p in track if t > float(ladder[1]) and
                               abs(p[2] - base[2]) <= 18 and math.dist(p, base) < 128), math.inf)
        print('column arrivals', exits)
        if reengage:
            assert not column and base == (672, -15, -103)
            before, after = live.split('omsetpos ')
            assert after.startswith('384.0 -64.0 -103.0')
            assert len(set(re.findall(r'CI_HIT ent (\d+) target 1 ', before))) >= 6
            goal = (384, -64, -103)
            sample = re.search(r'CI_POS ent \d+ t ([\d.]+)', after)
            assert sample, 'no movement samples after relocation'
            first = float(sample[1])
            assert 46 <= first <= 48 and max(exits.values()) < first
            for ent, track in tracks.items():
                held = [p for t, p in track if first - 1 <= t < first]
                assert held and all(math.dist(p, base) < 128 for p in held), (ent, 'not at first target')
                assert any(first <= t <= first + 3 and math.dist(p, goal) < 128 for t, p in track), ent
                assert track[-1][0] >= 55 and math.dist(track[-1][1], goal) < 128, ent
            resumed = set(re.findall(r'CI_HIT ent (\d+) target 1 ', after))
            flankers = set(re.findall(r'CI_SPREAD ent (\d+) ', before))
            print('redirect after contact', first, 'hitters', sorted(resumed), 'flankers', sorted(flankers))
            assert len(resumed) >= 6 and resumed & flankers
            return
        if shoulder:
            assert base == (672, -15, -103)
            passed = set()
            for ent, stamp, src, dst in re.findall(
                    r'CI_SPREAD ent (\d+) t ([\d.]+) from \(([^)]+)\) to \(([^)]+)\)', live):
                start, goal = (tuple(map(int, p.split())) for p in (src, dst))
                # A full radial gain could already pass without the new rule.
                if math.dist(start, base) < 128 or not 0 < math.dist(start, base) - math.dist(goal, base) < 32:
                    continue
                if any(0 < t - float(stamp) <= 1 and math.dist(p, goal) < 15 for t, p in tracks[ent]):
                    passed.add(ent)
            assert passed, 'no rear runner followed a short radial gain into the side file'
            print('shoulder pass', sorted(passed))
        # A first arrival can hide constant side-to-side movement behind
        # the front rank. Allow a real reposition, not repeated reversals.
        for ent, track in tracks.items():
            tail = [p for t, p in track if 48 <= t <= 55]
            assert len(tail) == 71, (ent, 'incomplete final approach')
            assert math.dist(tail[-1], base) < 128, (ent, 'lost contact')
            travel = sum(math.dist(a, b) for a, b in zip(tail, tail[1:]))
            assert travel - math.dist(tail[0], tail[-1]) <= 64, (ent, 'rear oscillation', travel)
        assert max(exits.values()) <= 55 and len(hits) >= 6
        return
    assert 'living 3 wave 1 spawned 3' in live and len(tracks) == 3
    if ladder_pose:
        assert fallback or gallery, 'use --ladder-pose with --fallback or --gallery'
        for ent in tracks:
            poses = {t: (clip, ground) for t, clip, ground in re.findall(
                rf'CI_FEET ent {ent} t ([\d.]+) anim (\S+) ground (\d+)', live)}
            ladder = re.findall(rf'CI_LADDER ent {ent} t ([\d.]+) at \(-?\d+ -?\d+ (-?\d+)\) '
                                r'exit \(-?\d+ -?\d+ (-?\d+)\)', live)
            rising = [(t, z) for (_, prev, _), (t, z, lip) in zip(ladder, ladder[1:])
                      if int(prev) < int(z) < int(lip) - 18]
            assert len(rising) >= 3, f'{ent}: missing vertical ascent'
            # Include stalled ticks between upward steps, not the approach
            # on foot or the jump away from the top of the ladder.
            for t, z, lip in ladder:
                if not (float(rising[0][0]) <= float(t) <= float(rising[-1][0]) and int(z) < int(lip) - 18):
                    continue
                assert poses.get(t) == ('std_xladder_up_a_a', '0'), (
                    f'{ent} climbing t{t} z{z}: {poses.get(t)}')
            landing = [clip for t, (clip, ground) in poses.items()
                       if float(ladder[-1][0]) < float(t) <= hits.get(ent, math.inf) and ground == '1']
            assert landing and not any('xladder' in clip for clip in landing), f'{ent}: bad ladder exit'
    if march or gallery:
        assert name == 'sudctf2' and not (damage or fallback or lower or bridge)
        assert 'godmode ON' in live and live == text
        arrivals = {}
        for ent, track in tracks.items():
            approach = live.split(f'CI_STATE ent {ent} ', 1)[0]
            # The long approach initially goes away from the base to get downstairs.
            assert any(t < 20 and math.dist(p, track[0][1]) > 256 for t, p in track), f'{ent} never left spawn'
            room = re.search(rf'CI_ROOM ent {ent} t ([\d.]+) .* wp (?:13|11)\b', approach)
            assert room and float(room[1]) < 90, f'{ent} never reached the ramp'
            arrivals[ent] = float(room[1])
            leg = [(t, p) for t, p in track if t <= arrivals[ent]]
            assert leg[-1][0] == arrivals[ent] and math.dist(leg[-1][1], (108, -2032, -11)) <= 145
            assert all(round(u - t, 2) == .1 and math.dist(p, q) <= 64
                       for (t, p), (u, q) in zip(leg, leg[1:])), f'{ent} discontinuous approach'
        print('ramp arrivals', arrivals)
        if not gallery:
            return
        from common_contact import contacts
        _, strikes = contacts(path)
        for ent, track in tracks.items():
            climb = [(float(t), int(z)) for t, z in re.findall(
                rf'CI_LADDER ent {ent} t ([\d.]+) at \(-?\d+ -?\d+ (-?\d+)\)', live)]
            assert climb and arrivals[ent] < climb[0][0] < climb[-1][0] < hits[ent] < 110
            assert min(z for _, z in climb) <= 10 and max(z for _, z in climb) >= 176
            assert all(round(u - t, 2) == .1 and abs(b - a) <= 24
                       for (t, a), (u, b) in zip(climb, climb[1:])), f'{ent} interrupted climb'
            assert all(round(u - t, 2) == .1 and math.dist(p, q) <= 64
                       for (t, p), (u, q) in zip(track, track[1:])), f'{ent} discontinuous motion'
            assert all(p[2] >= 128 for t, p in track if climb[-1][0] < t < hits[ent]), f'{ent} fell back'
            assert all(d <= 48.02 for _, d, *_ in strikes[ent]), f'{ent} hit outside reach'
    if bridge:
        assert lower and not damage, 'use --bridge with --lower and heretic'
        for ent, track in tracks.items():
            # A fall can look like success if the bot takes the long ramp back.
            crossing = [(t, z) for t, (_, y, z) in track if 2160 <= y <= 2450]
            assert crossing and min(z for _, z in crossing) >= 360, f'{ent} fell below the bridge'
            assert crossing[-1][0] - crossing[0][0] < 3, f'{ent} stalled on the bridge'
            assert hits.get(ent, math.inf) <= 56, f'{ent} did not reach the player in time'
    if lower:
        assert name == 'gerctf1'
        approach = live.split('CI_STATE ', 1)[0]
        # The authored lower entrance is distinct from the live spawn.
        assert re.search(r'CI_ROOM ent \d+ t [\d.]+ from \([^)]* 360\) to \(248 3200 248\) wp 37',
                         approach), 'no descent towards the defended room before detection'
        assert re.search(r'CI_NAV .* goal \(248 3200 248\) .* path [1-9]', approach), 'no supported walk'
        if not damage:
            from common_contact import contacts
            _, strikes = contacts(path)
            steps = re.findall(r'CI_ELBOW ent (\d+) t ([\d.]+) peer (\d+) gap ([\d.]+)', live)
            assert len(steps) == 1, f'expected one downhill recovery, got {steps}'
            actor, stamp, peer, gap = steps[0]
            assert 48 < float(gap) <= 72 and hits[peer] < float(stamp) < hits[actor] <= float(stamp) + .41
            for ent, track in tracks.items():
                assert all(round(u - t, 2) == .1 and math.dist(p, q) <= 80
                           for (t, p), (u, q) in zip(track, track[1:])), f'{ent}: check om_botdebug 7 or movement'
                assert all(d <= 48.02 for _, d, *_ in strikes[ent]), f'{ent}: hit outside reach'
    if fallback:
        assert name == 'sudctf1'
        approach = live.split('CI_STATE ', 1)[0]
        for ent, track in tracks.items():
            idle = re.findall(rf'CI_FRAME ent {ent} state idle t ([\d.]+) .* target 0$', approach, re.M)
            assert idle and any(t <= float(idle[-1]) and math.dist(p, track[0][1]) > 256
                                for t, p in track), f'{ent} never marched before detection'
            climb = [(float(t), int(z)) for t, z in re.findall(
                rf'CI_LADDER ent {ent} t ([\d.]+) at \(-?\d+ -?\d+ (-?\d+)\)', live)]
            assert climb and climb[-1][1] - climb[0][1] >= 56, f'{ent} missed ladder'
            assert all(round(t2 - t1, 2) == 0.1 and 0 <= z2 - z1 <= 24
                       for (t1, z1), (t2, z2) in zip(climb, climb[1:])), f'{ent} slipped'
            assert any(climb[-1][0] < t <= climb[-1][0] + 1 and abs(p[2] - base[2]) <= 18
                       for t, p in track), f'{ent} never reached landing'
        assert set(re.findall(r'CI_BASE_FALLBACK ent (\d+) ', approach)) == tracks.keys()
    assert re.search(r'CI_STATE ent \d+ alert t ', live), 'no natural alert'
    assert ('godmode ON' in text) != damage
    if damage:
        assert hits and 'Zombie Survive: ZOMBIE WINS' in text
    else:
        assert live == text and tracks.keys() == hits.keys()
    for ent, t in hits.items():
        track = tracks[ent]
        assert math.dist(track[0][1], base) > 256
        assert any(abs(stamp - t) < 0.4 and math.dist(p, base) < 96 for stamp, p in track), ent
        assert all(math.dist(a, b) <= 165 for (_, a), (_, b) in zip(track, track[1:])), ent


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--damage', action='store_true')
    parser.add_argument('--fallback', action='store_true')
    parser.add_argument('--lower', action='store_true')
    parser.add_argument('--bridge', action='store_true')
    parser.add_argument('--march', action='store_true')
    parser.add_argument('--gallery', action='store_true')
    parser.add_argument('--ladder-pose', action='store_true')
    parser.add_argument('--column', action='store_true')
    parser.add_argument('--shoulder', action='store_true')
    parser.add_argument('--reengage', action='store_true')
    parser.add_argument('logs', nargs='+', type=Path)
    args = parser.parse_args()
    for log in args.logs:
        check(log, args.damage, args.fallback, args.lower, args.bridge, args.march, args.gallery, args.ladder_pose, args.column, args.reengage, args.shoulder)
