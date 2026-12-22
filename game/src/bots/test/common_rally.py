#!/usr/bin/python3
"""dm/nycctf1: 50 in the upstairs preview stress test (see DEVIATIONS.md).
Add +om_after t55 'cmd omsetpos 168 1566 32 180 0' before +exec. Check
that latecomers hear a real melee call and follow the survivor downstairs.
Repeat at t45 with --no-detours --max-travel 20 --max-stall 4 to catch
long replans and stalls while the queue forms. With om_botdebug 5
report the longest uninterrupted reciprocal block (including yields) before arrival and
the largest queue behind that pair. Use --max-mutual-ticks 15 to
reject sustained face-offs (requires CI_BLOCK samples). Use
--arrival-radius 256 to include the queue behind the melee group.
For the coarse-grid detour regression use t45, join, rooms, approach,
pack, pressure, split, partial, tight, progress and rally on; reserve,
alert_ticks, riser, wall_shoulder and landing off. Compare common_refine
(om_survival_common_refine 0/1) with --max-yard-path 64 and --no-detours.
Repeat with om_survival_common_anticipate 1 for the local queue test.
Add --min-room-front 4 for a combined test: four distinct attackers per
second for ten seconds before leaving the room, then a full pursuit. Use
--max-stall 4 --arrival-radius 256; a jam can retain every target.
Add --no-reclimb to catch pursuers who get to the lower landing but
then run back through the upstairs room en route to the yard. The
distance from the survivor need never grow by 768 on this detour.
Use --max-yard-cells 1024 to catch expensive replacement searches even
if another pursuer later shares a good path and prevents the climb.
Use --max-door-pair 1.5 for side-by-side stalls at the lower sill.
Both hulls can be stopped by the world without a mutual CI_BLOCK.
With om_botdebug 5 and om_survival_common_gate 1, use --max-gate-ticks
15 to require actual yields and limit uninterrupted waiting per follower.
Use --no-yard-misses to reject empty plans even if all eventually arrive.
For the t55 outer_exit crowd compare --arrival-radius 256 --max-travel 9.6
--min-surround 5 with common_crowd_turn.py --outer --quiet --release.
"""
import argparse
import math
import re
import sys
from collections import defaultdict
from pathlib import Path


def report_blocks(yard, arrivals):
    contacts = defaultdict(set)
    for a, t, b in re.findall(r'CI_BLOCK ent (\d+) t ([\d.]+) ahead (\d+)', yard):
        if float(t) <= 80 and float(t) < min(arrivals.get(a, 81), arrivals.get(b, 81)):
            contacts[round(float(t) * 10)].add((int(a), int(b)))
    if not contacts:
        return
    # Waiting at a gate zeros forward input, so the bot blocking its
    # own leader has no CI_BLOCK of its own on that tick.
    for a, t, b in re.findall(r'CI_GATE ent (\d+) t ([\d.]+).*?leader (\d+)', yard):
        if float(t) <= 80 and float(t) < min(arrivals.get(a, 81), arrivals.get(b, 81)):
            contacts[round(float(t) * 10)].add((int(a), int(b)))
    longest = 0
    previous = {}
    for tick, pairs in sorted(contacts.items()):
        for a, b in pairs:
            if a >= b or (b, a) not in pairs:
                continue
            last, count = previous.get((a, b), (None, 0))
            count = count + 1 if last == tick - 1 else 1
            previous[a, b] = tick, count
            if count > longest:
                longest = count
                worst = (a, b, (tick - count + 1) / 10, tick / 10)
    print('mutual blocks: pairs', len(previous), 'longest ticks', longest,
          'pair/start/end', worst if longest else None)
    if longest:
        a, b, start, end = worst
        peak = 0
        for tick in range(round(start * 10), round(end * 10) + 1):
            # Walk the reverse contact graph on this tick only. A chain
            # from a different tick is not proof of a simultaneous jam.
            waiting = defaultdict(list)
            for follower, leader in contacts[tick]:
                waiting[leader].append(follower)
            group = {a, b}
            pending = [a, b]
            while pending:
                for follower in waiting[pending.pop()]:
                    if follower not in group:
                        group.add(follower)
                        pending.append(follower)
            if len(group) > peak:
                peak, at = len(group), tick / 10
        print('peak affected including pair', peak, 'at', at)
    return longest


def door_pair(yard, arrivals):
    # nycctf1 lower exit. CI_POS is staggered by slot; compare only
    # fresh observations, and never bridge a missing three-tick sample.
    latest = {}
    pairs = {}
    longest, worst = 0, None
    visits = set()
    for e, t, xyz in re.findall(r'CI_POS ent (\d+) t ([\d.]+) at \(([^)]+)\)', yard):
        tick = round(float(t) * 10)
        x, y, z = map(int, xyz.split())
        latest.pop(e, None)
        if (tick > 800 or float(t) >= arrivals.get(e, 81) or not
                (-572 <= x <= -512 and 1864 <= y <= 1876 and abs(z - 24) <= 4)):
            continue
        visits.add(e)
        for other, (at, ox, oy) in latest.items():
            if not 0 <= tick - at <= 2 or abs(abs(x - ox) - 32) > 2 or abs(y - oy) > 8:
                continue
            key = tuple(sorted((int(e), int(other))))
            # Count only the overlap of both sampled intervals. Each
            # participant must have reported again since the last pair.
            prev, start = pairs.get(key, ({}, tick))
            if tick - prev.get(e, tick) > 3 or at - prev.get(other, at) > 3:
                start = tick
            pairs[key] = {e: tick, other: at}, start
            if at - start > longest:
                longest, worst = at - start, (*key, start / 10, at / 10)
        latest[e] = tick, x, y
    print('lower sill visits', len(visits), 'longest side-by-side', longest / 10, 's pair/start/end', worst)
    return longest / 10 if visits else None


def surround(yard, active):
    # Count one direction per attacker per second. An empty half-circle
    # means the whole group is still approaching from the same side.
    tracks = defaultdict(list)
    for e, t, xyz in re.findall(r'CI_POS ent (\d+) t ([\d.]+) at \(([^)]+)\)', yard):
        if e in active and 69 <= float(t) <= 80:
            tracks[e].append((float(t), tuple(map(int, xyz.split()))))
    buckets = [dict() for _ in range(10)]
    for e, t in re.findall(r'CI_HIT ent (\d+) target 1 t ([\d.]+)', yard):
        t = float(t)
        if not 70 <= t < 80 or not tracks[e]:
            continue
        at, (x, y, z) = min(tracks[e], key=lambda row: abs(row[0] - t))
        if abs(at - t) <= 0.2 and math.dist((x, y, z), (168, 1566, 24)) <= 120:
            buckets[int(t) - 70][e] = math.degrees(math.atan2(y - 1566, x - 168))
    gap = 0
    for bucket in buckets:
        angles = sorted(bucket.values())
        if not angles:
            return 0, 360
        angles.append(angles[0] + 360)
        gap = max(gap, max(b - a for a, b in zip(angles, angles[1:])))
    return min(map(len, buckets)), gap


def check(path, no_detours=False, max_travel=None, max_stall=None, arrival_radius=384, min_attackers=0, min_surround=0,
          max_yard_path=None, min_room_front=0, no_reclimb=False, max_mutual_ticks=None, max_door_pair=None,
          max_gate_ticks=None, no_yard_misses=False, max_yard_cells=None):
    text = Path(path).read_text(errors='replace')
    room, moved, yard = text.partition('\nomsetpos 168.0 1566.0 32.0')
    if not moved or 'ShutdownGame' not in yard or 'godmode ON' not in room or re.search(
            'SnapPosition|ERROR:|ZOMBIE WINS|Segmentation fault', text):
        print(path, 'invalid survivor move or interrupted simulation')
        return False
    frames = defaultdict(list)
    for e, state, t, target in re.findall(r'CI_FRAME ent (\d+) state (\w+) t ([\d.]+).*?target (\d+)', room):
        frames[e].append((float(t), state, target))
    last = max((seq[-1][0] for seq in frames.values()), default=0)
    alerted = {e for e, seq in frames.items() if seq[-1][2] == '1' and seq[-1][0] >= last - 0.5}
    # A shared detour can take the column across the map without losing
    # its target. Distinguish that from a queue close to the stairwell.
    arrivals = {}
    landing = {}
    reclimbed = {}
    initial = {}
    farthest = {}
    still = defaultdict(list)
    longest = 0.0
    worst = None
    for e, t, xyz in re.findall(r'CI_POS ent (\d+) t ([\d.]+) at \(([^)]+)\)', yard):
        t = float(t)
        if t > 80 or e in arrivals:
            continue
        pos = tuple(map(int, xyz.split()))
        distance = math.dist(pos, (168, 1566, 24))
        initial.setdefault(e, distance)
        farthest[e] = max(farthest.get(e, 0), distance)
        if distance <= arrival_radius:
            arrivals[e] = t
            continue
        # nycctf1: only count the lower stair approach, not a survivor
        # follower who started upstairs or dropped onto another client.
        x, y, z = pos
        if x < -300 and y > 1800 and abs(z - 24) <= 18:
            landing.setdefault(e, t)
        if e in landing and y > 1880 and abs(z - 152) <= 18:
            reclimbed.setdefault(e, (landing[e], t))
        # Keep every possible start of a stop. A slow slide may leave the
        # first 16-unit ball while still inside the next one for seconds.
        if still[e] and t - still[e][-1][1] > 0.5:
            still[e].clear()
        still[e] = [(p, at) for p, at in still[e] if math.dist(pos, p) <= 16]
        still[e].append((pos, t))
        origin, since = still[e][0]
        elapsed = round(t - since, 2)
        if elapsed > longest:
            longest = elapsed
            worst = (int(e), since, t, origin)
    arrived = set(arrivals)
    mutual = report_blocks(yard, arrivals)
    detours = {e for e in initial if farthest[e] - initial[e] > 768}
    after = re.findall(r'CI_FRAME ent (\d+) state \w+ t ([\d.]+).*?target (\d+)', yard)
    start = min((float(t) for _, t, _ in after), default=0)
    # Logged seconds have two decimals. Do not reject 65.90 - 56.30
    # at an inclusive 9.6 s deadline due to floating-point subtraction.
    travel = round(max(arrivals.values(), default=start) - start, 2)
    untargeted = {e for e, _, target in after if target != '1'}
    active = {e for e, t, target in after if 79 <= float(t) <= 80 and target == '1'}
    calls = re.findall(r'CI_RALLY ent (\d+) target 1 t ([\d.]+) listener (\d+) dist ([\d.]+)', room)
    # A caller shouts when starting the attack, before any delayed contact.
    event = 'CI_WIND' if 'CI_WIND ent ' in room else 'CI_HIT'
    swings = set(re.findall(rf'{event} ent (\d+) target 1 t ([\d.]+)', room))
    attacking = {e for e, t in re.findall(r'CI_HIT ent (\d+) target 1 t ([\d.]+)', yard)
                 if 70 <= float(t) < 80 and e in active}
    times = sorted(set(float(t) for _, t, _, _ in calls))
    listeners = {e for _, _, e, _ in calls}
    print(path, 'alerted', len(alerted), 'calls', times, 'listeners', len(listeners),
          'no target', len(untargeted), 'radius', arrival_radius, 'reached yard', len(arrived), 'missing', sorted(set(frames) - arrived))
    print('detours >768', len(detours), 'of which missing', len(detours - arrived),
          'peak distance', round(max(farthest.values(), default=0)), 'last arrival after', round(travel, 1), 's')
    print('longest stall within 16 units', longest, 's ent/start/end/origin', worst)
    print('yard attackers t70-80', len(attacking), sorted(map(int, attacking)),
          'PASS' if len(attacking) >= min_attackers else 'FAIL')
    if not calls or len(listeners) != len(calls) or any(b - a < 6 for a, b in zip(times, times[1:])):
        return False
    for caller, t, e, d in calls:
        before = [s for s in frames[e] if s[0] < float(t)]
        if ((caller, t) not in swings or caller == e or not 0 < float(d) <= 1200 or
                not before or before[-1][1:] != ('idle', '0') or
                not any(0 <= at - float(t) <= 0.4 and target == '1' for at, _, target in frames[e])):
            print('invalid listener', e, t, d)
            return False
    rally = len(frames) == 50 and set(frames) == alerted == active and not untargeted
    route = (arrived == set(frames) and not (no_detours and detours)
             and (max_travel is None or travel <= max_travel)
             and (max_stall is None or longest <= max_stall))
    if max_mutual_ticks is not None:
        if mutual is None:
            print('no CI_BLOCK samples before arrival; use om_botdebug 5')
            return False
        route = route and mutual <= max_mutual_ticks
    if max_door_pair is not None:
        duration = door_pair(yard, arrivals)
        route = route and duration is not None and duration <= max_door_pair
    if max_gate_ticks is not None:
        held = {}
        worst_hold = 0
        for e, t, leader in re.findall(r'CI_GATE ent (\d+) t ([\d.]+).*?leader (\d+)', yard):
            if float(t) > 80 or float(t) >= arrivals.get(e, 81):
                continue
            if e == leader or e not in frames or leader not in frames:
                print('invalid gate yield', e, t, leader)
                return False
            # A change of leader does not mean the follower got to move.
            tick = round(float(t) * 10)
            last_tick, count = held.get(e, (None, 0))
            count = count + 1 if last_tick == tick - 1 else 1
            held[e] = tick, count
            worst_hold = max(worst_hold, count)
        print('gate followers', len(held), 'longest hold ticks', worst_hold)
        route = route and 0 < worst_hold <= max_gate_ticks
    if no_reclimb:
        print('lower landing', len(landing), 'back upstairs before yard', len(reclimbed), reclimbed)
        route = route and bool(landing) and not reclimbed
    if max_yard_path is not None or no_yard_misses or max_yard_cells is not None:
        # Match the destination, not the order of the command echo and server tick.
        plans = [(int(n), int(e), float(t), int(c)) for e, t, c, n in re.findall(
            r'CI_NAV ent (\d+) t ([\d.]+).*?goal \(168 1566 \d+\).*? cells (\d+) path (\d+)', text)
                 if float(t) <= 80]
        if max_yard_cells is not None:
            peak = max(((c, e, t) for _, e, t, c in plans), default=None)
            print('peak yard cells/ent/time', peak)
            route = route and peak is not None and peak[0] <= max_yard_cells
        if no_yard_misses:
            misses = [(e, t) for n, e, t, _ in plans if not n]
            print('yard plans', len(plans), 'empty', len(misses), 'first', misses[:1])
            route = route and bool(plans) and not misses
        if max_yard_path is not None:
            worst_plan = max(((n, e, t) for n, e, t, _ in plans if n), default=None)
            print('longest yard path/ent/time', worst_plan)
            route = route and worst_plan is not None and worst_plan[0] <= max_yard_path
    print('rally', 'PASS' if rally else 'FAIL', 'route', 'PASS' if route else 'FAIL')
    if min_room_front:
        from common_horde import room_front, tracks
        upstairs, front = room_front(room, tracks(room), 10)
        print('before move: upstairs', len(upstairs), 'min attackers/s over 10s', front,
              'PASS' if front >= min_room_front else 'FAIL')
        if front < min_room_front:
            return False
    if min_surround:
        count, gap = surround(yard, active)
        print('min attackers/s', count, 'largest empty arc', round(gap, 1), 'degrees')
        if count < min_surround or gap >= 180:
            return False
    return rally and route and len(attacking) >= min_attackers


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--no-detours', action='store_true', help='reject retreats of more than 768 units before arrival')
    parser.add_argument('--no-reclimb', action='store_true', help='require a lower landing visit and no returns upstairs before arrival')
    parser.add_argument('--max-travel', type=float, help='seconds from first post-move frame to last arrival')
    parser.add_argument('--max-stall', type=float, help='maximum seconds within 16 units before arrival')
    parser.add_argument('--max-mutual-ticks', type=int, help='consecutive ticks two pursuers may block each other')
    parser.add_argument('--max-door-pair', type=float, help='maximum seconds side by side at the lower sill')
    parser.add_argument('--max-gate-ticks', type=int, help='maximum consecutive ticks yielding at a narrow step')
    parser.add_argument('--max-yard-path', type=int, help='maximum cells in a complete CI_NAV route to the yard')
    parser.add_argument('--max-yard-cells', type=int, help='maximum cells searched per CI_NAV plan to the yard')
    parser.add_argument('--no-yard-misses', action='store_true', help='require yard CI_NAV samples and no empty paths')
    parser.add_argument('--arrival-radius', type=int, default=384, help='distance to the yard target in game units')
    parser.add_argument('--min-attackers', type=int, default=0, help='distinct active attackers in the yard at t70-80')
    parser.add_argument('--min-room-front', type=int, default=0, help='upstairs attackers per second in the last 10s before moving')
    parser.add_argument('--min-surround', type=int, default=0, help='attackers per second surrounding the player at t70-80')
    parser.add_argument('logs', nargs='+')
    args = parser.parse_args()
    if args.arrival_radius <= 0:
        parser.error('--arrival-radius must be positive')
    sys.exit(not all([check(path, args.no_detours, args.max_travel, args.max_stall, args.arrival_radius,
                            args.min_attackers, args.min_surround, args.max_yard_path, args.min_room_front,
                            args.no_reclimb, args.max_mutual_ticks, args.max_door_pair, args.max_gate_ticks,
                            args.no_yard_misses, args.max_yard_cells)
                      for path in args.logs]))
