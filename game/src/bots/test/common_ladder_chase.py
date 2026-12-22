#!/usr/bin/python3
"""sudctf1 common_base_room.py --fallback fixture, om_botdebug 7, god mode.
Use om_survival_common_ladder_{approach,hold,exit,chase,lane} 1. Compare
30 and 60 FPS caps separately: the latter can lose a runner before first sight.
For the full wave use om_survival_test_zombies 12 and om_survival_common_bend_file 1.
Repeat with om_survival_test_player_spot "672 -15 -103 180" at spawn to
exercise the ladder sides (om_survival_common_ladder_grip 0 vs 1).
For --handoff leave grip off and compare om_survival_common_ladder_handoff 0 vs 1.
At t24.5 cmd omsetpos 240 -97 -195 0 0,
at t33.5 cmd omsetpos 608 -15 -103 180 0, quit t55. Move only the survivor.
For --corner enable handoff, rooms and om_survival_common_nav_links 1;
replace the second move with cmd omsetpos 258 258 -103 180 0 (behind a turn).
For --side use the --corner setup plus --sweep and om_survival_common_ladder_contact 1.
This tests the foot queue through landing, not the separate --corner attack quota.
For --foot run --corner in real time with ladder_contact and ladder_clearance.
Check the whole ascent independently of which approach each runner took.
For --redirect also move to 608 -15 -103 180 0 at t35.8 during the ascent.
For --crossing compare om_survival_common_contour 0/1 on the initial
approach alone (same fixture; check both trio and full wave).
For --sweep use the full wave at cap 165, contour and contour_sweep on;
check the duck under a rider, the following runners and the eventual crossing.
For --rim use the 12-runner corner with contour on, grip off; compare
om_survival_common_rim 0/1 for a sustained attack via the wall-side strip.
For --room use --side with om_survival_common_make_room 1 and g3_debug 1. Check that a
screened runner enters contact and both keep fighting after the sidestep.
For --encircle add om_survival_common_encircle 1 to --room. Check a
three-runner file opens from the front and remains in strike range.
"""
import math
import re
import sys
from pathlib import Path


def check_foot(log):
    upper = log.split('omsetpos ')[-1]
    assert upper.startswith('258.0 258.0 -103.0') and 'ShutdownGame' in log
    assert not re.search(r'ERROR:|SnapPosition|overflow|ZOMBIE WINS', log)
    assert 'CI_LADDER_SIDE ' in upper and 'CI_NAV_LINK ' in log
    tracks = {}
    for ent, stamp, xyz in re.findall(r'CI_POS ent (\d+) t ([\d.]+) at \(([^)]+)\)', upper):
        t, p = float(stamp), tuple(map(int, xyz.split()))
        path = tracks.setdefault(ent, [])
        if path:
            u, q = path[-1]
            assert round(t - u, 2) == .1 and math.dist(q, p) <= 64, (ent, t, q, p)
        path.append((t, p))
    assert len(tracks) == 12
    missed = {}
    for ent, path in tracks.items():
        climb = re.search(rf'CI_FEET ent {ent} t ([\d.]+) anim std_xladder_up_a_a ground 0', upper)
        if not climb or not any(t > float(climb[1]) and x > 330 and abs(z + 103) < 4
                                for t, (x, _, z) in path):
            missed[ent] = path[-1]
            continue
        assert path[-1][0] >= 54 and all(abs(z + 103) < 4 for t, (_, _, z) in path if t >= 50), ent
    hits = set(re.findall(r'CI_HIT ent (\d+) target 1 ', upper))
    print('climbed', len(tracks) - len(missed), 'hits', sorted(hits), 'missed', missed)
    assert not missed and len(hits) >= 4


def check_handoff(log, cohort):
    # The server can select the ladder one tick before printing omsetpos.
    # On this fixed chase the target remains upstairs and the route is valid.
    climbing = set(re.findall(r'CI_LADDER ent (\d+) t ([\d.]+) ', log))
    foot, left, lost = {}, {}, []
    for line in log.splitlines():
        chase = re.match(r'CI_LADDER_CHASE ent (\d+) .* foot \(-?\d+ -?\d+ (-?\d+)\)', line)
        if chase:
            foot[chase[1]] = int(chase[2])
            left.pop(chase[1], None)
        pos = re.match(r'CI_POS ent (\d+) t ([\d.]+) at \(-?\d+ -?\d+ (-?\d+)\) left (\d+)', line)
        if not pos or pos[1] not in foot:
            continue
        ent, stamp, z, remaining = pos.groups()
        if left.get(ent) == '1' and remaining == '0' and abs(int(z) - foot[ent]) <= 18 and (ent, stamp) not in climbing:
            lost.append((ent, stamp))
        left[ent] = remaining
    assert left.keys() == cohort, ('missing chase trace', cohort ^ left.keys())
    assert not lost, ('last cell discarded before ladder control', len(lost), lost[:6])


def check_redirect(log):
    # Check the whole wave against the new destination, not the old path end.
    _, lower, turn, moved = log.split('omsetpos ')
    assert lower.startswith('240.0 -97.0 -195.0') and turn.startswith('258.0 258.0 -103.0')
    assert moved.startswith('608.0 -15.0 -103.0')
    linked = set(re.findall(r'CI_NAV_LINK ent (\d+) .* goal \(258 258 -103\)', lower + turn))
    assert len(linked) == 12
    arrived, last = {}, {}
    for ent, stamp, xyz in re.findall(r'CI_POS ent (\d+) t ([\d.]+) at \(([^)]+)\)', turn + moved):
        t, pos = float(stamp), tuple(map(int, xyz.split()))
        if ent in last:
            u, prev = last[ent]
            assert round(t - u, 2) == .1 and math.dist(prev, pos) <= 64, (ent, u, t)
        last[ent] = t, pos
    for ent, stamp, xyz in re.findall(r'CI_POS ent (\d+) t ([\d.]+) at \(([^)]+)\)', moved):
        pos = tuple(map(int, xyz.split()))
        if abs(pos[2] + 103) < 4 and math.dist(pos, (608, -15, -103)) <= 120:
            arrived.setdefault(ent, float(stamp))
    hits = set(re.findall(r'CI_HIT ent (\d+) target 1 ', moved))
    print('redirect', arrived, 'attackers', sorted(hits))
    assert linked == arrived.keys() and hits.intersection(linked)


def check_crossing(log, sweep=False):
    approach = log.split('omsetpos ')[0]
    grounded = set(re.findall(r'CI_FEET ent (\d+) t ([\d.]+) anim \w+ ground 1 ', approach))
    bank, deck, last = {}, {}, {}
    for ent, stamp, xyz in re.findall(r'CI_POS ent (\d+) t ([\d.]+) at \(([^)]+)\)', approach):
        t, pos = float(stamp), tuple(map(int, xyz.split()))
        x, y, z = pos
        if ent in last:
            u, prev = last[ent]
            assert round(t - u, 2) == .1 and math.dist(prev, pos) <= 64, (ent, u, t)
        last[ent] = t, pos
        assert z >= -280, ('fall before ladder', ent, t, pos)
        # A runner may cross the bank airborne over another's shoulders.
        if x < -940 and -1280 <= y < -1160:
            bank.setdefault(ent, t)
        if ent in bank and -900 < x < -760 and -1160 <= y <= -1050 and abs(z + 195) <= 6 and (ent, stamp) in grounded:
            deck.setdefault(ent, t)
    assert len(last) in (3, 12) and f'living {len(last)} wave 1 spawned {len(last)}' in approach
    assert last.keys() == deck.keys(), ('no grounded crossing', last.keys() - deck.keys())
    if sweep:
        assert len(deck) == 12
        # Check the next grounded step, not just a steering decision.
        ducks = re.findall(r'CI_BANK_DUCK ent (\d+) t ([\d.]+) at \(([^)]+)\) peer (\d+) clearance ([\d.]+)', approach)
        assert ducks, 'no rider on the sloping bank'
        for ent, stamp, xyz, peer, clearance in ducks:
            assert peer != ent and peer in deck and 0 <= float(clearance) < 18
            x, y, z = map(int, xyz.split())
            tick = f'{float(stamp) + .1:.2f}'
            step = re.search(rf'CI_POS ent {ent} t {re.escape(tick)} at \(([^)]+)\)', approach)
            assert step and (ent, tick) in grounded, ('lost footing', ent, tick)
            nx, ny, nz = map(int, step[1].split())
            assert abs(nx - x) < 16 and ny > -1160 and z < nz <= z + 18 and nz >= -200, ('missed lip', ent, tick, xyz, step[1])
            assert re.search(rf'CI_FEET ent {ent} t {re.escape(tick)} anim cch_\w+ ground 1 ', approach)
            across = re.escape(f'{deck[ent]:.2f}')
            assert re.search(rf'CI_FEET ent {ent} t {across} anim std_\w+ ground 1 ', approach)
        waits = re.findall(r'CI_BANK_WAIT ent (\d+) t ([\d.]+) peer (\d+)', approach)
        assert waits, 'no blocked downhill pass'
        for ent, stamp, peer in waits:
            assert ent != peer and peer in deck and bank[ent] <= float(stamp) < deck[ent]
        print('duck', ducks, 'yield', waits)
    print('grounded crossings', len(deck), 'last', max(deck.values()))


def check_rim(log):
    check_crossing(log)
    _, lower, upper = log.split('omsetpos ')
    assert lower.startswith('240.0 -97.0 -195.0') and upper.startswith('258.0 258.0 -103.0')
    tracks, hits = {}, {}
    for ent, stamp, xyz in re.findall(r'CI_POS ent (\d+) t ([\d.]+) at \(([^)]+)\)', upper):
        tracks.setdefault(ent, {})[float(stamp)] = tuple(map(int, xyz.split()))
    assert len(tracks) == 12
    for ent, stamp in re.findall(r'CI_HIT ent (\d+) target 1 t ([\d.]+)', upper):
        hits.setdefault(ent, []).append(float(stamp))
    flankers = []
    for ent, times in hits.items():
        # Require the same runner to clear the back of the front rank,
        # turn along the wall and keep attacking, not just touch the strip.
        track = tracks[ent]
        if len(times) < 2 or track[times[0]][1] < 290:
            continue
        if any(t < times[0] and x >= 320 and y >= 290 and abs(z + 103) < 4
               for t, (x, y, z) in track.items()):
            flankers.append(ent)
    print('wall flank', flankers, 'upper attackers', sorted(hits))
    assert flankers and len(hits) >= 4


def check_room(path, log, encircle=False):
    from common_contact import contacts

    _, lower, upper = log.split('omsetpos ')
    assert lower.startswith('240.0 -97.0 -195.0') and upper.startswith('258.0 258.0 -103.0')
    tracks, hits = {}, {}
    for ent, stamp, xyz in re.findall(r'CI_POS ent (\d+) t ([\d.]+) at \(([^)]+)\)', upper):
        tracks.setdefault(ent, {})[float(stamp)] = tuple(map(int, xyz.split()))
    assert len(tracks) == 12
    # Use actual impact origins, not the integer-rounded CI_POS samples.
    _, impacts = contacts(path)
    for ent, rows in impacts.items():
        for t, gap, *_ in rows:
            if t in tracks[ent]:
                assert gap <= 48.02, ('out of reach', ent, t, gap)
                hits.setdefault(ent, []).append(t)
    opened = []
    for lead, stamp, rear in re.findall(r'CI_ROOM ent (\d+) t ([\d.]+) rear (\d+)', upper):
        t = float(stamp)
        assert math.dist(tracks[rear][t], (258, 258, -103)) > 48
        if all(sum(t < h <= t + 3 for h in hits.get(e, [])) >= 2 for e in (lead, rear)):
            opened.append((lead, rear, t))
    print('opened', opened, 'upper attackers', sorted(hits))
    assert opened, 'no screened runner reached sustained contact'
    assert sum(len(times) >= 2 for times in hits.values()) >= 4, 'front still sealed'
    if encircle:
        files = []
        for lead, stamp, mid, rear in re.findall(r'CI_ENCIRCLE ent (\d+) t ([\d.]+) mid (\d+) rear (\d+)', upper):
            t = float(stamp)
            assert math.dist(tracks[rear][t], (258, 258, -103)) > 48
            if all(sum(t < h <= t + 4 for h in hits.get(e, [])) >= 2 for e in (lead, mid, rear)):
                files.append((lead, mid, rear, t))
        print('sustained files', files)
        assert files, 'rear runner never joined both front attackers'


def check(path, handoff=False, corner=False, redirect=False, crossing=False, rim=False, sweep=False, side=False, room=False):
    log = path.read_text(errors='replace')
    assert re.search(r'^(?:SpawnServer|Map): dm/sudctf1$', log, re.M)
    assert 'ShutdownGame' in log and 'godmode ON' in log
    assert not re.search(r'ERROR:|SnapPosition|overflow|ZOMBIE WINS', log)
    if crossing or sweep:
        return check_crossing(log, sweep)
    if redirect:
        return check_redirect(log)
    if rim:
        return check_rim(log)
    if room:
        return check_room(path, log, room == '--encircle')
    if side:
        check_crossing(log)
        corner = True
    approach, lower, upper = log.split('omsetpos ')
    target = '258.0 258.0 -103.0' if corner else '608.0 -15.0 -103.0'
    assert lower.startswith('240.0 -97.0 -195.0') and upper.startswith(target)
    # Follow the same bodies across both survivor moves. An eventual arrival
    # must not hide a fall on the initial ramp or a missing rear runner.
    last = {}
    tracks = {}
    bridge = {}
    for phase, section in [('approach', approach), ('lower', lower), ('upper', upper)]:
        seen = set()
        for ent, stamp, xyz in re.findall(r'CI_POS ent (\d+) t ([\d.]+) at \(([^)]+)\)', section):
            t, p = float(stamp), tuple(map(int, xyz.split()))
            seen.add(ent)
            if phase == 'approach' and -900 < p[0] < -760 and -1160 <= p[1] <= -1050 and abs(p[2] + 195) <= 6:
                bridge.setdefault(ent, t)
            if ent in last:
                u, q = last[ent]
                assert round(t - u, 2) == .1 and math.dist(q, p) <= 64, (phase, ent, last[ent], t, p)
            if phase == 'upper':
                tracks.setdefault(ent, []).append((t, p))
            else:
                assert p[2] >= -280, (phase, 'fall', ent, last.get(ent), t, p)
            last[ent] = t, p
        if phase == 'approach':
            cohort = seen
            assert len(cohort) in (3, 12) and f'living {len(cohort)} wave 1 spawned {len(cohort)}' in approach
            # Check the whole file, not just the runner whose turn changed.
            assert cohort == bridge.keys(), ('missed rail crossing', cohort - bridge.keys())
            print('bridge', bridge)
        else:
            assert seen == cohort, (phase, 'changed cohort', seen ^ cohort)
    attackers = set(re.findall(r'CI_HIT ent (\d+) target 1 ', lower))
    assert attackers, 'no contact downstairs'
    if handoff:
        check_handoff(lower + upper, cohort)
    hits, exits, missed = {}, {}, {}
    for ent, track in tracks.items():
        rungs = [(float(t), int(z)) for t, z in re.findall(
            rf'CI_LADDER ent {ent} t ([\d.]+) at \(-?\d+ -?\d+ (-?\d+)\)', upper)]
        poses = re.findall(rf'CI_FEET ent {ent} t ([\d.]+) anim (\w+) ground (\d)', upper)
        # PMove can catch the side before the planner reports CI_LADDER.
        lift = next((float(t) for t, clip, ground in poses
                     if clip == 'std_xladder_up_a_a' and ground == '0'), math.inf)
        start = min(next((t for t, z in rungs if z < -170), math.inf), lift)
        lip = next((t for t, z in rungs if t > start and z > -145), math.inf)
        top = next((t for t, (x, y, z) in track if t > lip and x > 330 and abs(z + 103) < 4), None)
        # A pair can keep losing the face and re-grabbing the bottom rung.
        lifted = False
        for t, (_, _, z) in track:
            if t < start:
                continue
            if top and t >= top:
                break
            if z >= -165:
                lifted = True
            assert not (lifted and z <= -195), ('fell back to foot', ent, t)
        if not top:
            missed[ent] = (track[0], track[-1])
            continue
        exits[ent] = top
        climbing = [i for i, (t, clip, ground) in enumerate(poses)
                    if start <= float(t) < top and clip == 'std_xladder_up_a_a' and ground == '0']
        assert climbing, ('missing climb', ent)
        end = climbing[-1] + 1
        land = next((i for i in range(end, len(poses)) if poses[i][2] == '1'), None)
        assert land is not None and land > end, ('missing airborne exit', ent)
        assert all(clip == 'std_jrun_fwd_a_a' for _, clip, _ in poses[end:land]), ent
        assert poses[land][1] not in ('std_xladder_up_a_a', 'std_jrun_fwd_a_a'), ent
        hit = re.search(rf'CI_HIT ent {ent} target 1 t ([\d.]+)', upper)
        if hit:
            assert float(hit[1]) > top
            if corner:
                assert any(top < t <= float(hit[1]) and y > 190 and abs(z + 103) < 4
                           for t, (_, y, z) in track), ('missed upper corridor', ent)
            hits[ent] = float(hit[1])
    print(path, 'lower', sorted(attackers), 'exits', exits, 'upper hits', hits)
    assert not missed, missed
    if corner:
        assert re.search(r'CI_NAV_LINK ent \d+ .* goal \(258 258 -103\)', lower + upper), 'no ladder edge'
    if side:
        assert len(exits) == 12 and hits
        waiting = {}
        for ent, stamp, free in re.findall(r'CI_LADDER_SIDE ent (\d+) t ([\d.]+) .* free ([\d.]+)', upper):
            if float(free) < 1:
                waiting.setdefault(ent, float(stamp))
        assert waiting, 'no side blocked by a peer'
        for ent, start in waiting.items():
            assert any(start < t < exits[ent] and x <= 289 and abs(z + 199) <= 2
                       for t, (x, _, z) in tracks[ent]), ('did not round the foot on the floor', ent)
        print('side queue', waiting)
        return
    assert attackers.intersection(hits) and len(hits) >= (3 if len(tracks) == 3 else 6)


if __name__ == '__main__':
    if sys.argv[1:2] == ['--foot'] and sys.argv[2:]:
        for arg in sys.argv[2:]:
            check_foot(Path(arg).read_text(errors='replace'))
        sys.exit(0)
    handoff = sys.argv[1:2] == ['--handoff']
    corner = sys.argv[1:2] == ['--corner']
    redirect = sys.argv[1:2] == ['--redirect']
    crossing = sys.argv[1:2] == ['--crossing']
    rim = sys.argv[1:2] == ['--rim']
    sweep = sys.argv[1:2] == ['--sweep']
    side = sys.argv[1:2] == ['--side']
    room = sys.argv[1] if sys.argv[1:2] in (['--room'], ['--encircle']) else None
    paths = sys.argv[2:] if handoff or corner or redirect or crossing or rim or sweep or side or room else sys.argv[1:]
    if not paths:
        sys.exit('usage: common_ladder_chase.py [--handoff|--corner|--redirect|--crossing|--rim|--sweep|--side|--room|--encircle|--foot] LOG [LOG ...]')
    for arg in paths:
        check(Path(arg), handoff, corner, redirect, crossing, rim, sweep, side, room)
