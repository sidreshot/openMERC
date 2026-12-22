#!/usr/bin/python3
"""nycctf1, preview with 50 common, om_botdebug 7, god mode, t55 yard move
as in common_rally.py. Detect repeated snap-backs *after* reaching the yard.
A single necessary reversal (e.g. to dismount) is not a failure. Run alongside
common_rally.py --arrival-radius 256 --min-surround 5 to check pressure.
Use --dismount to require a row exit and no riders in the final ten seconds.
For --release enable om_survival_common_tail_lane, add a second move at
t80.5 (cmd omsetpos 168 1310 32 90 0) and run through t84 or later.
Use --stairs for the full lower-landing to yard regression. A clean
descent must not strand the following row on the shoulders of the first.
Use --outer with om_survival_common_outer_exit 1 to check a real landing
from the rear of the file, not just the decision to step sideways.
Use --near-file with outer_exit and near_file enabled on the t55 profile.
Require the arriving runner to stay inside the yard after the shortcut.
Add --slot with release_slot enabled to check the neighbouring landing too.
Use --crossing on the t55.1 move (first yard CI_PREY t56.4), om_botdebug 8,
upright, near_file, release_slot and clear_head: the runner must not duck
or stall when another lands beside it. Compare with clear_head disabled.
Add --paired-drop for the two riders trapped over the same file on this move.
Use --yard-rechase on that profile with the t80.5 second move, through t88.
Use --curb-step with --paired-drop for the curb crossing on that move.
Use --curb-turn for the whole pass including the front row and first hit.
Compare curb_retry off/on with curb_turn enabled, logging through t88.
Use --row-brake on the same t55.1 run for the blocked rear file before t65.
Use --flank-gap on that run to check the first flat row as the right lane opens.
"""
import argparse
import math
import re
import sys
from collections import defaultdict
from pathlib import Path


def check(path, dismount=False, smooth=False, quiet=False, release=False, stairs=False, outer=False,
          near_file=False, slot=False, crossing=False, paired_drop=False, yard_rechase=False, curb_turn=False,
          curb_step=False, row_brake=False, flank_gap=False):
    text = Path(path).read_text(errors='replace')
    room, move, yard = text.partition('\nomsetpos 168.0 1566.0 32.0')
    if not move or 'godmode ON' not in room or 'ShutdownGame' not in yard or re.search(
            r'SnapPosition|ERROR:|ZOMBIE WINS|Segmentation fault', text):
        print(path, 'invalid rally')
        return False
    target = (168, 1566, 24)
    prey = {round(float(t) * 10) for t, xyz in re.findall(r'CI_PREY ent 1 t ([\d.]+) at \(([^)]+)\)', yard)
            if math.dist(tuple(map(float, xyz.split())), target) <= 1}
    if not prey.issuperset(range(600, 801)):
        print(path, 'missing or moving survivor')
        return False
    actors = defaultdict(dict)
    for ent, time, xyz in re.findall(r'CI_POS ent (\d+) t ([\d.]+) at \(([^)]+)\)', yard):
        tick = round(float(time) * 10)
        if 600 <= tick <= 800:
            actors[ent][tick] = tuple(map(int, xyz.split()))
    if len(actors) != 50 or any(len(track) != 201 for track in actors.values()):
        print(path, 'need all 50 trajectories at 10 Hz from t60 through t80')
        return False
    if paired_drop:
        # Both riders must actually touch the yard floor, not just move off
        # the original carrier or pass the problem down the file.
        for ent in ('26', '62'):
            track = actors.get(ent, {})
            if not track or track[622][2] < target[2] + 60:
                print('missing paired rider', ent)
                return False
            grounded = {round(float(t) * 10) for t in re.findall(
                rf'CI_FEET ent {ent} t ([\d.]+) anim \S+ ground 1 ', yard)}
            landed = next((t for t in range(623, 701)
                           if t in grounded and abs(track[t][2] - target[2]) <= 1), None)
            if landed is None:
                print('rider never grounded by t70', ent)
                return False
            if any(math.dist(track[t - 1], track[t]) > 32 for t in range(623, landed + 1)):
                print('discontinuous descent', ent)
                return False
            print('paired rider landed', ent, landed / 10)
        if math.dist(actors['26'][622], actors['62'][622]) > 40:
            print('riders not adjacent')
            return False
    if crossing or paired_drop or yard_rechase or curb_turn or curb_step or row_brake or flank_gap:
        if not re.search(r'CI_PREY ent 1 t 56\.40 at \(168\.\d+ 1566\.', text) or re.search(
                r'CI_PREY ent 1 t 56\.30 at \(168\.\d+ 1566\.', text):
            print('wrong yard move tick')
            return False
    if flank_gap:
        run = actors['49']
        if (math.dist(run[604], (171, 1662, 24)) > 2 or
                actors['56'][604][1] - actors['56'][606][1] < 12):
            print('missing opening beside front row')
            return False
        print('opening t60.4–60.8', [run[t] for t in range(604, 609)])
        if min(run[t][0] for t in range(605, 609)) < run[604][0] - 3 or run[608][0] < 173:
            return False
        for ent, track in actors.items():
            for tick in range(604, 612):
                if snap_back(track[tick - 1], track[tick], track[tick + 1], target):
                    print('flank snap-back', ent, tick / 10)
                    return False
    if row_brake:
        # A stopped row closes the last leg. The runner should settle at
        # the right shoulder, not slide left for one tick and double back.
        run = actors['45']
        if math.dist(run[639], (104, 1729, 24)) > 2 or any(
                math.dist(actors[e][639], actors[e][t]) > 2 for e in ('24', '58') for t in range(640, 644)):
            print('missing stopped row')
            return False
        print('rear file t63.9–64.4', [run[t] for t in range(639, 645)])
        if min(run[t][0] for t in range(640, 645)) < run[639][0] - 1 or math.dist(run[644], (114, 1729, 24)) > 2:
            return False
        for ent, track in actors.items():
            for tick in range(639, 651):
                if snap_back(track[tick - 1], track[tick], track[tick + 1], target):
                    print('rear row snap-back', ent, tick / 10)
                    return False
    if curb_turn or curb_step:
        # A runner overtaking on the east side steps onto a low curb. Don't
        # let dropping the route or stopping short masquerade as a smooth pass.
        lane = {round(float(t) * 10): tuple(map(int, xyz.split())) for t, xyz in re.findall(
            r'CI_POS ent 51 t (8[34]\.\d+) at \(([^)]+)\)', yard)}
        if not lane.keys() >= set(range(832, 850)) or not re.search(
                r'CI_PREY ent 1 t 81\.80 at \(168\.\d+ 1310\.', yard) or lane[834][0] < 240:
            print('missing outside pass')
            return False
        print('curb entry, next stride, landing', lane[835], lane[836], lane[839])
        if not (lane[834][2] == lane[839][2] == 24 and lane[835][2] > 24 and lane[839][1] <= 1364):
            return False
        if any(lane[t][1] >= lane[t - 1][1] or math.dist(lane[t], lane[t - 1]) > 32 for t in range(835, 840)):
            return False
    if curb_turn:
        behind = next((t for t in range(833, 850) if lane[t][1] <= 1278), None)
        reverse = max(lane[t][1] - lane[t - 1][1] for t in range(833, (behind or 849) + 1))
        hits = [float(t) for t in re.findall(r'CI_HIT ent 51 target 1 t ([\d.]+)', yard) if 81.8 < float(t) <= 85.8]
        print('outside pass', lane[832], lane[835], 'behind tick', behind, 'max backstep', reverse, 'hits', hits)
        if not behind or reverse > 4 or not hits or any(
                math.dist(lane[t], lane[t - 1]) > 32 for t in range(833, 850)):
            return False
        # Don't transfer the reversal to a neighbour during the same pass.
        front = defaultdict(dict)
        for ent, time, xyz in re.findall(r'CI_POS ent (\d+) t (8[1-8]\.\d+) at \(([^)]+)\)', yard):
            tick = round(float(time) * 10)
            if 818 <= tick <= 880:
                front[ent][tick] = tuple(map(int, xyz.split()))
        if front.keys() != actors.keys() or any(len(track) != 63 for track in front.values()):
            print('incomplete second chase')
            return False
        for ent, track in front.items():
            for tick in range(819, 880):
                a, b, c = track[tick - 1], track[tick], track[tick + 1]
                if snap_back(a, b, c, (168, 1310, 24)):
                    print('second chase snap-back', ent, tick / 10, a, b, c)
                    return False
    if yard_rechase:
        # Compare the whole pack, not just the first attacker. The old
        # t55.1 approach keeps 21 runners in range after the second move.
        goal = (168, 1310, 24)
        moved = {round(float(t) * 10) for t, xyz in re.findall(r'CI_PREY ent 1 t ([\d.]+) at \(([^)]+)\)', yard)
                 if math.dist(tuple(map(float, xyz.split())), goal) <= 1}
        if not moved.issuperset(range(820, 881)) or not re.search(r'CI_PREY ent 1 t 81\.80 at \(168\.\d+ 1310\.', yard):
            print('missing second yard move or incomplete follow-up')
            return False
        final = {ent: tuple(map(int, xyz.split())) for ent, xyz in re.findall(
            r'CI_POS ent (\d+) t 88\.00 at \(([^)]+)\)', yard)}
        if final.keys() != actors.keys():
            print('incomplete t88 crowd')
            return False
        close = sum(math.dist(xyz, goal) <= 256 for xyz in final.values())
        hits = [float(t) for t in re.findall(r'CI_HIT ent \d+ target 1 t ([\d.]+)', yard) if 81.8 <= float(t) <= 88]
        print('second chase t88 within 256', close, 'hits', len(hits), 'first', min(hits, default=None))
        if close < 21 or len(hits) < 31 or min(hits) > 82.5:
            return False
    if crossing:
        # Follow the whole approach, not just the distance to the survivor:
        # a lateral arc around the landing is expected; losing a stride is not.
        feet = {round(float(t) * 10): clip for t, clip in re.findall(
            r'CI_FEET ent 47 t ([\d.]+) anim (\S+) ground 1 ', yard)}
        if actors['59'][653][2] < 64 or actors['59'][656][2] != 24:
            print('missing shoulder descent')
            return False
        run = actors['47']
        for t in range(653, 660):
            step = math.dist(run[t - 1], run[t])
            if step < 10 or not feet.get(t, '').startswith('std_r'):
                print('broken stride at landing', t / 10, round(step, 1), feet.get(t))
                return False
        print('continuous run past landing', run[652], run[659])
    if near_file or slot or crossing:
        # A shorter plan can still drift out around the far side of the pack.
        entries = re.findall(r'CI_NEAR_FILE ent (\d+) t ([\d.]+) .*? steps (\d+)', yard)
        arrivals = []
        for ent, time, steps in entries:
            tick = round(float(time) * 10)
            if not 600 <= tick < 700 or ent not in actors:
                continue
            track = actors[ent]
            if math.dist(track[tick], target) <= 256:
                continue
            outside = [t for t in range(tick, 801) if math.dist(track[t], target) > 256]
            arrivals.append((ent, time, steps, (outside[-1] + 1) / 10))
            if not 1 <= int(steps) <= 6 or outside[-1] >= tick + 10:
                print('long approach after near file', arrivals[-1])
                return False
            # A runner can overshoot a final corner and spend several ticks
            # turning back without ever triggering a two-tick snap-back.
            closest = 256
            for t in range(outside[-1] + 1, min(tick + 21, 801)):
                distance = math.dist(track[t], target)
                if distance - closest > 10:
                    print('near file backstep', ent, t / 10, round(distance - closest, 1))
                    return False
                closest = min(closest, distance)
        print('near file (runner, start, steps, settled within 256)', arrivals)
        if not arrivals:
            return False
    if slot:
        # Cancelling the last step into a sprint can transfer the reversal
        # to a neighbour who was already stepping down into the same lane.
        drops = re.findall(r'CI_DISMOUNT ent (\d+) t ([\d.]+) on \d+ to \(([^)]+)\)', yard)
        crossings = set()
        for runner, time, peer in re.findall(r'CI_LAST_SLOT ent (\d+) t ([\d.]+) peer (\d+)', yard):
            t = round(float(time) * 10)
            if not any(e == runner and float(start) <= float(time) <= float(start) + 2
                       for e, start, _, _ in arrivals):
                continue
            if math.dist(actors[runner][t], actors[peer][t]) > 46:
                print('no adjacent blocker', runner, time, peer)
                return False
            for rider, start, xyz in drops:
                begin = round(float(start) * 10)
                landing = tuple(map(int, xyz.split()))
                if not 0 <= t - begin <= 10 or math.dist(actors[runner][t], landing) > 64:
                    continue
                track = actors[rider]
                if track[t][2] < landing[2] + 60 or (runner, rider, begin) in crossings:
                    continue
                crossings.add((runner, rider, begin))
                for tick in range(t + 1, begin + 21):
                    if math.dist(track[tick], landing) > math.dist(track[tick - 1], landing) + 10:
                        print('blocked landing', rider, tick / 10, landing)
                        return False
                    if abs(track[tick][2] - landing[2]) <= 1:
                        print('clear landing', runner, peer, rider, time, tick / 10)
                        break
                else:
                    print('no touchdown', rider, start)
                    return False
        if not crossings:
            print('no occupied shortcut near a dismount')
            return False
    peak = total = 0
    worst = None
    for ent, track in actors.items():
        if all(math.dist(pos, target) > 256 for pos in track.values()):
            print(path, 'never reached yard:', ent)
            return False
        turns = []
        for tick in range(601, 800):
            a, b, c = track[tick - 1], track[tick], track[tick + 1]
            if not snap_back(a, b, c, target):
                continue
            total += 1
            turns = [t for t in turns if tick - t < 20]
            turns.append(tick)
            if len(turns) > peak:
                peak = len(turns)
                worst = (ent, turns[0] / 10, tick / 10, a, b, c)
    print(path, 'snap-backs', total, 'peak per actor in 2s', peak, 'worst', worst)
    stable = peak < 5
    if smooth or quiet:
        # Replanning can also send a stationary queue out and back more
        # slowly than a two-tick snap. Count non-overlapping excursions.
        loops = defaultdict(int)
        for ent, track in actors.items():
            start = 700
            for end in range(702, 801):
                for t in range(max(start, end - 8), end - 1):
                    if math.dist(track[t], track[end]) <= 3 and any(
                            math.dist(track[t], track[i]) >= 10 for i in range(t + 1, end)):
                        loops[ent] += 1
                        start = end
                        break
        print('return loops t70-80', dict(loops))
        if total or sum(loops.values()) > (0 if quiet else 3):
            stable = False
    if dismount or stairs or outer or paired_drop:
        # Count all high hulls, not just the bot originally stuck. A runner
        # stepping off can leave a different one riding the same queue.
        high = {tick: sorted(int(e) for e, track in actors.items()
                             if track[tick][2] >= target[2] + 60)
                for tick in range(700, 801)}
        print('peak high hulls t70-80', max(map(len, high.values())), 'last', high[800])
        if any(high.values()) or total > 4:
            return False
        if any(math.dist(track[t], target) > 256 for track in actors.values() for t in high):
            print('crowd left the yard')
            return False
    for kind, required in (('ROW', dismount), ('OUTER', outer)):
        if not required:
            continue
        # A planned exit alone does not prove PMove got the rider down.
        for ent, time, support in re.findall(rf'CI_{kind}_EXIT ent (\d+) t ([\d.]+) on (\d+)', yard):
            tick = round(float(time) * 10)
            if not 600 <= tick < 700 or ent not in actors or support not in actors:
                continue
            track = actors[ent]
            if kind == 'OUTER' and (tick - 1 not in track or math.dist(track[tick - 1][:2], target[:2]) <= 104):
                continue
            if track[tick][2] - actors[support][tick][2] < 60:
                continue
            grounded = {round(float(t) * 10) for t in re.findall(
                rf'CI_FEET ent {ent} t ([\d.]+) anim \S+ ground 1 ', yard)}
            landed = next((t for t in range(tick + 1, tick + 21)
                           if t in grounded and abs(track[t][2] - target[2]) <= 1), None)
            if landed is not None:
                print(kind.lower(), 'exit', ent, 'from', support, 'start/end', tick / 10, landed / 10)
                break
        else:
            print('no', kind.lower(), 'shoulder exit to yard floor within 2s')
            return False
    if release:
        # The same follower must respond when the target leaves the ring.
        before, moved, after = yard.partition('\nomsetpos 168.0 1310.0 32.0')
        waiting = {e for e, t in re.findall(r'CI_TAIL_LANE ent (\d+) t ([\d.]+)', before)
                   if 79 <= float(t) <= 80 and e in actors}
        # The first new server sample can precede the client command echo.
        prey_move = re.search(r'CI_PREY ent 1 t ([\d.]+) at \(168\.\d+ 1310\.\d+ ', yard)
        if not moved or not waiting or not prey_move:
            print('missing second move or waiting follower')
            return False
        start = round(float(prey_move[1]) * 10)
        for ent in waiting:
            chase = {round(float(t) * 10): int(y) for t, y in re.findall(
                rf'CI_POS ent {ent} t ([\d.]+) at \(-?\d+ (-?\d+) ', yard)}
            hit = re.search(rf'CI_HIT ent {ent} target 1 t ([\d.]+)', after)
            if (start not in chase or start - 1 not in chase or chase[start] >= chase[start - 1] or not hit or
                    not start <= round(float(hit[1]) * 10) <= start + 10):
                print('no immediate pursuit or no hit within one second', ent)
                return False
            print('released', ent, 'move/hit', start / 10, hit[1])
    return stable


def snap_back(a, b, c, target):
    return (math.dist(b, target) <= 256 and max(a[2], b[2], c[2]) - min(a[2], b[2], c[2]) <= 4
            and min(math.dist(a[:2], b[:2]), math.dist(b[:2], c[:2])) >= 6 and math.dist(a[:2], c[:2]) <= 5)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dismount', action='store_true')
    parser.add_argument('--outer', action='store_true', help='require a rear rider to reach the yard floor')
    parser.add_argument('--near-file', action='store_true', help='require an abbreviated approach and stable arrival within 1s')
    parser.add_argument('--slot', action='store_true', help='also require a clear landing next to the occupied shortcut')
    parser.add_argument('--crossing', action='store_true', help='check the t55.1 pass beside a descending runner')
    parser.add_argument('--paired-drop', action='store_true', help='check both t55.1 riders reach the floor')
    parser.add_argument('--yard-rechase', action='store_true', help='require baseline pressure after the second t55.1 move')
    parser.add_argument('--curb-step', action='store_true', help='require forward strides over the curb through landing')
    parser.add_argument('--curb-turn', action='store_true', help='check the entire outside pass through first contact')
    parser.add_argument('--row-brake', action='store_true', help='settle behind the stopped row without reversing')
    parser.add_argument('--flank-gap', action='store_true', help='avoid reversing across a gap opening beside the row')
    parser.add_argument('--smooth', action='store_true', help='no snaps and no increase over three late loops')
    parser.add_argument('--quiet', action='store_true', help='no snaps or late return loops in the whole crowd')
    parser.add_argument('--release', action='store_true', help='check pursuit after moving south at t80.5')
    parser.add_argument('--stairs', action='store_true', help='require no reclimb, no returns, clear floor and sustained pressure')
    parser.add_argument('logs', nargs='+')
    args = parser.parse_args()
    results = []
    for path in args.logs:
        if args.stairs:
            from common_rally import check as rally
            results.append(rally(path, no_detours=True, no_reclimb=True, arrival_radius=256,
                                 max_stall=4, max_travel=20, max_yard_path=64, min_surround=5))
        results.append(check(path, args.dismount, args.smooth, args.quiet or args.stairs,
                             args.release, args.stairs, args.outer, args.near_file, args.slot, args.crossing,
                             args.paired_drop, args.yard_rechase, args.curb_turn, args.curb_step, args.row_brake,
                             args.flank_gap))
    sys.exit(not all(results))
