#!/usr/bin/python3
"""Run --scene east or south like common_pursuit.py, then check the logs.
One setup relocation, then four seconds of ordinary movement input. Measure
arrivals from the actual stop, not the scheduled release of the key.
For backlog recovery only, pair --scene jam with --release. It disables
the lintel exit before the sprint and restores it at om_after t58.
"""
import argparse
import math
import re
import sys
from pathlib import Path

import common_horde
import common_pursuit
from common_contact import contacts


def check(path, sill=False, corridor=False, stack=False, release=False, seam=False, yield_lane=False, finish=False,
          low_rider=False, settle=False, ledge=False, rebound=False, pocket=False, follow_gap=False, relay=False):
    text, hits = contacts(path)
    if text.count('\nomsetpos ') != 1:
        raise ValueError('expected one setup relocation')
    yard = text.split('\nomsetpos 168.0 1566.0 32.0')[1]
    prey = [(float(t), tuple(map(float, p.split()))) for t, p in
            re.findall(r'CI_PREY ent 1 t ([\d.]+) at \((.*?)\)', yard)]
    if not prey or prey[-1][0] < 80 or math.dist(prey[0][1], (168, 1566, 24)) > 10:
        raise ValueError('incomplete player trace; use om_botdebug 8')
    steps = [math.dist(a, b) for (_, a), (_, b) in zip(prey, prey[1:])]
    goal = prey[-1][1]
    travel = math.dist(prey[0][1], goal)
    if travel < 200 or max(steps) > 36 or sum(d > 5 for d in steps) < 8:
        raise ValueError('expected continuous sprint, not a pinned or relocated player')
    stop = prey[1 + max(i for i, (_, p) in enumerate(prey) if math.dist(p, goal) > 4)][0]
    if stop > 52:
        raise ValueError('no stable stop after sprint')
    tracks = common_horde.tracks(yard)
    arrivals = {e: next((at for at, p in rows if at >= stop and math.dist(p, goal) <= 256), None)
                for e, rows in tracks.items()}
    late = sorted(int(e) for e, t in arrivals.items() if t is None or t > stop + 20)
    # Use G3 contact origins; CI_PREY is not sampled at the instant of damage.
    strikes = [(t, e, gap) for e, rows in hits.items() for t, gap, *_ in rows if t >= prey[0][0]]
    minimum = min(len({e for t, e, _ in strikes if s <= t < s + 1}) for s in range(70, 80))
    live = common_horde.check(path, expected=50, attackers=5, front=0)
    print(path.parent.name, 'travel', round(travel, 1), 'stop', stop, goal,
          'within 256 in 20s', len(arrivals) - len(late), 'late', late,
          'min attackers/s t70-80', minimum, 'first strike', min(strikes, default=None))
    passed = not late
    if settle or ledge:
        # West of the east opening a stationary runner can lose support
        # one step above the floor. Require the actual airborne stall,
        # not just a clean run in which the queue formed differently.
        feet = {(e, float(t)): int(g) for e, t, g in re.findall(
            r'CI_FEET ent (\d+) t (\S+) anim \S+ ground (\d) ', yard)}
        stalls = []
        for e, rows in tracks.items():
            for (t, p), (at, q) in zip(rows, rows[1:]):
                x, y, z = p
                if (t < stop or not (110 <= x < 160 and 1540 <= y <= 1600 and z == 40)
                        or q != p or round(at - t, 2) != .1 or feet.get((e, t)) != 0 or feet.get((e, at)) != 0):
                    continue
                support = next((j for j, pos in rows if j > at and pos[2] <= z
                                and feet.get((e, j)) == 1), None)
                landing = next((j for j, pos in rows if j > at and abs(pos[2] - 24) <= 1
                                and feet.get((e, j)) == 1), None)
                stalls.append((e, t, support, landing))
                break
        print('unsupported at step height (id, start, supported, lower floor)', stalls)
        passed = goal[0] > 600 and bool(stalls) and 'cratered' not in yard and all(
            support is not None and support - t <= .5 and end is not None and end - t <= (.5 if settle else 5)
            for _, t, support, end in stalls)
    if seam:
        # A short step to a wall only counts if the runner then gets
        # past the blocker. Ignore the lateral step and planned endpoint.
        turns = re.findall(r'CI_SEAM ent (\d+) t ([\d.]+) ', yard)
        advanced = []
        for e, tick in turns:
            start = float(tick)
            if start < stop:
                continue
            origin = next(p for at, p in tracks[e] if at == start)
            for at, p in tracks[e]:
                if start < at <= start + 1 and abs(p[2] - goal[2]) <= 4 and math.dist(p, goal) <= math.dist(origin, goal) - 16:
                    advanced.append((e, start, at, origin, p))
                    break
        print('wall turns', len(turns), 'advanced within one second', advanced)
        passed = bool(advanced)
    if yield_lane or finish:
        # The runner behind, not the one moving aside, must gain ground.
        events = re.findall(r'CI_YIELD ent (\d+) t ([\d.]+) peer (\d+)', yard)
        moved, repeats = [], []
        seen = set()
        for e, tick, peer in events:
            start = float(tick)
            if start < stop:
                continue
            if e in seen:
                repeats.append((e, start))
            seen.add(e)
            origin = next(p for at, p in tracks[peer] if at == start)
            for at, p in tracks[peer]:
                if start < at <= start + 1 and abs(p[2] - goal[2]) <= 4 and math.dist(p, goal) <= math.dist(origin, goal) - 16:
                    moved.append((e, peer, start, at, origin, p))
                    break
        print('lane yields', len(events), 'repeats', repeats, 'follower advanced', moved)
        passed = bool(moved) and not repeats
        if finish:
            # Reproduce the old 15-unit waypoint tolerance swallowing the
            # final part of a side step. Do not count a one-tick arrival.
            short, reached, cleared = [], [], []
            for e, tick, peer, src, via in re.findall(
                    r'CI_YIELD ent (\d+) t (\S+) peer (\d+) from \((.*?)\) via \((.*?)\)', yard):
                start = float(tick)
                if start < stop:
                    continue
                a, b = tuple(map(int, src.split())), tuple(map(int, via.split()))
                side = 0 if a[0] != b[0] else 1
                positions = dict(tracks[e])
                gap = abs(positions[round(start + .1, 1)][side] - b[side])
                if not 1 < gap < 15:
                    continue
                short.append((e, peer, start, gap))
                if abs(positions[round(start + .2, 1)][side] - b[side]) <= 1:
                    reached.append(e)
                    if any(row[:3] == (e, peer, start) for row in moved):
                        cleared.append(e)
            print('unfinished steps', short, 'reached wall', reached, 'peer advanced', cleared)
            passed = passed and bool(cleared) and len(short) == len(reached)
    if pocket or follow_gap or relay:
        # Score actual relief of the file, not a successful BFS or a
        # sideways step the next runner never gets to use.
        passes = []
        turns = [(e, float(t)) for e, t in re.findall(r'CI_SEAM ent (\d+) t (\S+) ', yard)]
        for e, tick, peer in re.findall(r'CI_POCKET ent (\d+) t (\S+) peer (\d+)', yard):
            t = float(tick)
            if t < stop:
                continue
            rear = dict(tracks[peer])
            lead = dict(tracks[e])
            end = round(t + 1, 1)
            if end not in rear or end not in lead:
                continue
            gain = math.dist(rear[t], goal) - math.dist(rear[end], goal)
            print('pocket', e, t, 'follower', peer, 'gain after 1s', round(gain, 1), 'lead', lead[t], lead[end])
            if follow_gap or relay:
                turn = next((at for actor, at in turns if actor == peer and t <= at < end), None)
                if turn is None or not any(turn < at <= end and math.dist(pos, lead[t]) <= 8
                                           for at, pos in tracks[peer]):
                    continue
            if gain >= 16 and abs(rear[end][2] - goal[2]) <= 4 and math.dist(lead[end], goal) <= 120:
                passes.append((e, peer, t))
        passed = goal[0] > 600 and bool(passes)
        if relay:
            chains = [(a, b, c) for a, b, t in passes for leader, c, at in passes
                      if leader == b and a != c and t < at <= t + 4]
            print('successive wall turns', chains)
            passed = passed and bool(chains)
        if pocket or relay:
            passed = passed and len(arrivals) - len(late) >= 24
    if sill or corridor or stack or release or low_rider or rebound:
        # Isolate crossing the entrance from filling the corridor beyond it.
        # The last full sample before enabling the exit in the jam fixture.
        start = 59.0 if release else stop
        if release:
            riders = [e for e, rows in tracks.items() for t, (x, y, z) in rows
                      if t == start and 160 <= x <= 240 and 1440 <= y <= 1616 and z > 64]
            print('east backlog at', start, riders)
            if len(riders) < 2 or any(float(t) < start for t in re.findall(r'CI_SILL ent \d+ t ([\d.]+)', yard)):
                raise ValueError('expected a stacked entrance with sill disabled before release')
        crossed = set()
        longest = 0
        for e, rows in tracks.items():
            since = None
            for t, (x, y, z) in rows:
                if x >= 256 and 1470 <= y <= 1584 and abs(z - 28) < 4:
                    crossed.add(e)
                if t < start or not (208 <= x <= 240 and 1470 <= y <= 1584 and z > 64):
                    since = None
                    continue
                if since is None:
                    since = t
                longest = max(longest, t - since)
        print('east sill crossed', len(crossed), 'longest rider seconds', round(longest, 2))
        passed = goal[0] > 600 and len(crossed) >= 20 and longest <= 2.5
        if stack or release or low_rider or rebound:
            # A blocked second row lies outside the sill rectangle. Keep
            # timing even after it leaves. Floor height alone also matches
            # the last airborne tick; require support on that same tick.
            grounded = {(e, float(t)) for e, t in re.findall(
                r'CI_FEET ent (\d+) t (\S+) anim \S+ ground 1 ', yard)}
            drops, stranded = [], []
            for e, rows in tracks.items():
                since = None
                for t, (x, y, z) in rows:
                    if t < start:
                        continue
                    if since is None and 160 <= x <= 240 and 1440 <= y <= 1616 and z > 64:
                        since = t
                    if since is not None and abs(z - 24) <= 18 and (e, t) in grounded:
                        drops.append((round(t - since, 2), e, since, t))
                        since = None
                if since is not None:
                    stranded.append((e, since))
            print('east stack landings', len(drops), 'slowest', max(drops, default=None), 'stranded', stranded)
            passed = passed and bool(drops) and not stranded and max(drops)[0] <= 2.5
            if rebound:
                # A rider can start falling, step back onto a moving carrier
                # and need another exit. Ignore the four-unit floor lip.
                exits = [(e, float(t)) for e, t in re.findall(r'CI_SILL ent (\d+) t (\S+)', yard)]
                checked, bounced = [], []
                for _, e, since, end in drops:
                    first = next((t for peer, t in exits if peer == e and since <= t < end), None)
                    if first is None:
                        continue
                    heights = [p[2] for t, p in tracks[e] if first <= t <= end]
                    checked.append((e, first, end))
                    if any(z - min(heights[:i]) >= 8 for i, z in enumerate(heights) if i):
                        bounced.append((e, heights))
                print('sill exits to floor', checked, 'rebounded', bounced)
                passed = passed and bool(checked) and not bounced
            if low_rider:
                # A crouched carrier can leave a rider below the usual
                # Z > 64 trigger. Require two consecutive elevated ticks
                # and count the landing, not the steering decision.
                low = []
                for e, rows in tracks.items():
                    for (t, (x, y, z)), (at, pos) in zip(rows, rows[1:]):
                        if (t < start or not (160 <= x <= 240 and 1440 <= y <= 1616 and 59 <= z <= 68)
                                or not 59 <= pos[2] <= 68 or round(at - t, 2) != .1):
                            continue
                        landing = next((j for j, p in rows if j > at and abs(p[2] - 24) <= 18
                                        and (e, j) in grounded), None)
                        low.append((e, t, landing))
                        break
                print('low riders (id, start, landed)', low)
                passed = passed and bool(low) and all(end and end - t <= 2.5 for _, t, end in low)
        if corridor:
            # A runner on another's shoulders, or one who briefly crossed
            # the radius before backing out, is not holding a second file.
            held = min(sum(abs(z - goal[2]) <= 4 and math.dist((x, y, z), goal) <= 256
                           for rows in tracks.values() for at, (x, y, z) in rows if at == tick / 10)
                       for tick in range(700, 800))
            print('east corridor minimum on floor within 256 t70-80', held)
            passed = passed and held >= 20
    return (live and len(tracks) == 50 and passed and minimum >= 2 and
            not re.search(r'CI_FRAME .* target 0\b', yard) and
            all(rows[-1][0] >= 80 for rows in tracks.values()) and
            all(0 < gap <= 48.02 for _, _, gap in strikes))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--scene', choices=('east', 'south', 'jam'))
    scope = parser.add_mutually_exclusive_group()
    scope.add_argument('--sill', action='store_true', help='east entrance only, not full pursuit')
    scope.add_argument('--corridor', action='store_true', help='east entrance plus sustained floor occupancy')
    scope.add_argument('--stack', action='store_true', help='east entrance plus time to floor from both rows')
    scope.add_argument('--rebound', action='store_true', help='stack plus no climb back onto shoulders after a sill exit')
    scope.add_argument('--pocket', action='store_true', help='east side pocket frees a follower and at least 24 arrive')
    scope.add_argument('--follow-gap', action='store_true', help='named follower advances after a short wall step')
    scope.add_argument('--relay', action='store_true', help='two successive followers fill the opening and at least 24 arrive')
    scope.add_argument('--low-rider', action='store_true', help='also require a low shoulder crossing and landing')
    scope.add_argument('--settle', action='store_true', help='land after losing support at the east approach')
    scope.add_argument('--ledge', action='store_true', help='recover support in 0.5s and reach lower floor in 5s')
    scope.add_argument('--release', action='store_true', help='clear an existing backlog in the jam fixture')
    scope.add_argument('--seam', action='store_true', help='require actual progress following a short wall step')
    scope.add_argument('--yield-lane', action='store_true', help='check the follower after a wall-side yield')
    scope.add_argument('--finish', action='store_true', help='check the second tick of a wall-side yield')
    parser.add_argument('logs', type=Path, nargs='*')
    args = parser.parse_args()
    if bool(args.scene) == bool(args.logs):
        parser.error('use --scene or supply logs')
    if args.scene:
        if args.scene == 'jam':
            print('om_after t25 "set om_survival_common_sill 0"')
            print('om_after t58 "set om_survival_common_sill 1"')
        common_pursuit.scene(45, 'moveleft' if args.scene == 'south' else 'back')
    else:
        sys.exit(not all([check(path, args.sill, args.corridor, args.stack, args.release, args.seam,
                                args.yield_lane, args.finish, args.low_rider, args.settle, args.ledge, args.rebound,
                                args.pocket, args.follow_gap, args.relay) for path in args.logs]))
