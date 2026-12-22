#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""sudctf1: 12 commons, om_botdebug 7, godmode, ladder chase profile.
At t24.5 cmd omsetpos 96 -659 -195 0 0; at t33.5 cmd omsetpos 96 -768 -135 180 0.
Run through t46. Require actual motion, crest, grounded contact, not just a clip.
--lane: enable om_survival_common_mantle_lane alongside mantle and ladder_exit.
Require a blocked rear runner to move along the foot and join the attack.
--tie: also enable om_survival_common_shoulder_tie; require the front and
the newly admitted climber to both land hits after the same shoulder step.
--bank: with om_survival_common_mantle_approach 1, cap 165, require the
two rear runners on the sloping bank to advance without a fall.
--settling: also require the descending target case (cap 999, no refresh).
--queue: with om_survival_common_mantle_queue 1, both back markers must
stay upstairs, including a runner skirting a second blocked shoulder.
--link: enable om_survival_common_mantle_link on the same Low profile, run
to t55. Require actual climbs at both routed sides and all 12 on the deck.
--entry-approach: High cap 30, link plus om_survival_common_mantle_entry.
Trace the rear runner from a stalled approach to a supported landing.
--entry: also require the original seven attackers, including the runner.
--notch: same High approach with om_survival_common_notch. Require the
screened centre to join both shoulders without replacing an attacker.
--wall: real-time Low cap 165, no timedemo; enable mantle_link and
mantle_near. Require the two stranded runners and the original attackers.
--wall-ground: same run. Check the actual lift and supported touchdown
of every runner, including the far side outside the --wall centre box.
--short-edge: add mantle_edge on the --wall run. Neither west runner
should take a lap around the yard to get onto the occupied deck.
--crest: same as --short-edge with mantle_crest. A runner screened by
two attackers must not lunge back and forth across the unsupported lip.
--release: score the shoulder handoff independently of the old formation.
Require a real opening and sustained contact, not just a stationary bot.
--edge-exit: GLES cap 60, link plus mantle_near and mantle_edge. The
short crossing must not send its runner around the outside of the deck
and displace the incoming east runner from its planned takeoff.
"""
import math
import re
import sys
from collections import defaultdict
from pathlib import Path


def check(path, lane=False, tie=False, bank=False, settling=False, queue=False, link=False, entry=False,
          contact=False, notch=False, wall=False, ground=False, short_edge=False, edge_exit=False,
          crest_guard=False, release=False):
    text = path.read_text(errors='replace')
    before, marker, chase = text.partition('omsetpos 96.0 -768.0 -135.0')
    if not marker or 'omsetpos 96.0 -659.0' not in before or 'godmode ON' not in before or (
            'ShutdownGame' not in chase or re.search(r'SnapPosition|ERROR:|Segmentation fault', text)):
        raise ValueError(f'incomplete run {path}')
    # The first launch can share a tick with the relocation; its ground
    # sample precedes the console acknowledgement on that same tick.
    feet = {(e, round(float(t)*10)): (clip, g) for e, t, clip, g in re.findall(
        r'CI_FEET ent (\d+) t (\S+) anim (\S+) ground (\d)', text if ground else chase)}
    hits = defaultdict(list)
    for e, t in re.findall(r'CI_HIT ent (\d+) target 1 t (\S+)', chase):
        hits[e].append(round(float(t)*10))
    tracks = defaultdict(dict)
    for e, t, x, y, z in re.findall(r'CI_POS ent (\d+) t (\S+) at \((-?\d+) (-?\d+) (-?\d+)\)', chase):
        tracks[e][round(float(t)*10)] = (int(x), int(y), int(z))
    climbed, takeoff, contacts, snaps = {}, {}, [], []
    ascending = defaultdict(set)
    for e, track in tracks.items():
        for tick, (x, y, z) in track.items():
            if not (-32 <= x <= (224 if link else 200) and -840 <= y <= -648):
                continue
            if tick - 1 in track and z - track[tick - 1][2] > 36:
                snaps.append((e, tick))
            if x > 200 or y > -696 or abs(z + 135) > 2:
                continue
            if e in climbed or feet.get((e, tick), ('', ''))[1] != '1':
                continue
            start = max((t for t in range(tick - 12, tick) if t in track and track[t][2] <= -195 and
                         (track[t][1] >= -696 or (link and not 0 <= track[t][0] <= 192))), default=None)
            if start is None:
                continue
            rise = [t for t in range(start, tick) if feet.get((e, t)) == ('std_xladder_up_a_a', '0')]
            if len(rise) < 2 or not any(feet.get((e, t)) == ('std_jrun_fwd_a_a', '0')
                                       for t in range(rise[-1] + 1, tick)):
                continue
            for t in rise:
                ascending[t].add(e)
            climbed[e] = tick
            takeoff[e] = start
            if any(t >= tick and t in track and abs(track[t][2] + 135) <= 2 for t in hits.get(e, [])):
                contacts.append(e)
    peak = max(map(len, ascending.values()), default=0)
    print(path.parent.name, 'landed ticks', climbed, 'parallel', peak, 'then attacked', contacts,
          'all attackers', sorted(hits), 'snaps', snaps)
    if link or entry or wall or ground or release:
        settled = {e for e, trail in tracks.items() if all(
            t in trail and 0 <= trail[t][0] <= 192 and -840 <= trail[t][1] <= -696 and
            abs(trail[t][2] + 135) <= 2 and feet.get((e, t), ('', ''))[1] == '1'
            for t in range(500, 541))}
    if release:
        late = {e for e, times in hits.items() if any(500 <= t <= 540 for t in times)}
        start = climbed.get('61')
        if (not start or len(settled) != 12 or len(late) < 7 or not {'56', '61', '63'} <= late or
                any(z < -280 for trail in tracks.values() for x, y, z in trail.values())):
            return False
        openings = [round(float(t)*10) for t in re.findall(r'CI_SHOULDER ent 63 t (\S+) .* follower 61\b', chase)]
        strikes = [t for t in hits['61'] if start < t <= start + 35 and
                   feet.get(('61', t), ('', ''))[1] == '1' and tracks['61'][t][1] <= -728]
        print('shoulder', openings, 'grounded hits', strikes, 'late', sorted(late))
        if len(strikes) < 2 or not any(start < t < strikes[0] for t in openings):
            return False
        if any(not (0 <= trail[t][0] <= 192 and -840 <= trail[t][1] <= -704 and
                    abs(trail[t][2] + 135) <= 2) for trail in tracks.values() for t in range(430, 541)):
            return False
    if edge_exit:
        if '62' not in climbed or climbed['62'] > 430 or 'CI_MANTLE_EDGE ent 62 ' not in chase:
            return False
        outside = [i for i in range(climbed['62'], 451) if not 0 <= tracks['62'][i][0] <= 192]
        print('east edge overhang ticks', outside)
        if outside:
            return False
    if short_edge:
        plans, lifts = {}, {}
        for e, t, probe, x, y in re.findall(
                r'CI_MANTLE_EDGE ent (\d+) t (\S+) probe (\d) foot \((-?\d+) (-?\d+) ', chase):
            tick = round(float(t) * 10)
            if tick >= 420:
                (plans if probe == '1' else lifts).setdefault(e, (tick, (int(x), int(y))))
        print('short crossings: planned', plans, 'launched', lifts)
        ok = True
        for e in ('60', '62'):
            trail = tracks[e]
            travel = sum(math.dist(trail[i], trail[i + 1]) for i in range(420, 500))
            gap = math.dist(trail[420], (96, -768, -135))
            print('edge', e, 'gap', round(gap), 'travel', round(travel))
            if (trail[420][0] >= 0 or trail[420][2] > -195 or travel > 2 * gap or
                    e not in plans or e not in lifts or e not in climbed or
                    not plans[e][0] < lifts[e][0] == takeoff[e] < climbed[e] <= 500 or
                    math.dist(plans[e][1], lifts[e][1]) > 16):
                ok = False
        if not ok or math.dist(plans['60'][1], plans['62'][1]) < 32:
            return False
    if wall or ground:
        late = {e for e, times in hits.items() if any(500 <= t <= 540 for t in times)}
        missed = set(tracks) - settled
        print('settled', len(settled), 'missing', sorted(missed), 'late attackers', sorted(late))
        if (wall and missed) or not {'55', '58'} <= climbed.keys() or not {'53', '54', '56', '57', '59', '63'} <= late:
            return False
        if any(z < -280 for trail in tracks.values() for x, y, z in trail.values()):
            return False
    if crest_guard:
        if '61' not in climbed or not {'56', '63'} <= late:
            return False
        # The first step can slide along the neighbour. Once both
        # shoulders are in place, watch for a full-width reversal.
        start = climbed['61'] + 10
        trail = tracks['61']
        if start >= 420 or any(t not in trail for t in range(start, 421)):
            return False
        xs = [trail[t][0] for t in range(start, 421)]
        travel = sum(abs(x - y) for x, y in zip(xs, xs[1:]))
        print('crest 61 lateral travel', travel, 'span', max(xs) - min(xs))
        if travel > 32 or max(xs) - min(xs) > 16:
            return False
    if ground:
        # Check crest position separately from first support: a runner
        # can move along the edge before PMove reports ground. Require
        # no fall after touchdown and continuous support at t50-54.
        landed, off_mark = {}, set()
        for e, t, x, y in re.findall(r'CI_MANTLE ent (\d+) t (\S+) at .*? land \((-?\d+) (-?\d+) -135\)', chase):
            start = round(float(t) * 10)
            trail = tracks[e]
            if trail[start][2] > -195 or feet[e, start][1] != '1':
                continue
            end = next((i for i in range(start + 1, start + 13) if feet.get((e, i), ('', ''))[1] == '1'), None)
            if end is None or end > 500:
                continue
            clips = [feet[e, i][0] for i in range(start + 1, end)]
            crest = any(abs(trail[i][2] + 135) <= 2 and
                        (trail[i][0] - int(x))**2 + (trail[i][1] - int(y))**2 <= 8**2
                        for i in range(start + 1, end + 1))
            if (clips.count('std_xladder_up_a_a') < 2 or clips[-1] != 'std_jrun_fwd_a_a' or
                    any(abs(trail[i][2] - trail[i-1][2]) > 36 for i in range(start + 1, end + 1))):
                continue
            if (all(abs(trail[i][2] + 135) <= 2 for i in range(end, 541)) and
                    all(feet[e, i][1] == '1' for i in range(500, 541))):
                landed[e] = end
                if not crest:
                    off_mark.add(e)
        print('supported touchdowns', landed, 'outside predicted landing', sorted(off_mark))
        if off_mark or landed.keys() != tracks.keys() or any(
                not (0 <= p[540][0] <= 192 and -840 <= p[540][1] <= -696) for p in tracks.values()):
            return False
    if entry:
        attackers = {'53', '55', '56', '58', '61', '62', '63'}
        late = [t for t in hits.get('56', []) if t >= climbed.get('56', 999) and t in tracks['56']]
        print('settled', len(settled), 'lost contact', sorted(attackers - hits.keys()), '56 hits', late)
        step = re.search(r'CI_MANTLE_ENTRY ent 56 t (\S+) foot \((-?\d+) (-?\d+) ', chase)
        if (not step or '56' not in takeoff or len(settled) != 12 or not attackers - {'56'} <= hits.keys() or
                (contact and (not attackers <= hits.keys() or len(late) < 2)) or
                any(z < -280 for trail in tracks.values() for x, y, z in trail.values())):
            return False
        tick, fx, fy = round(float(step[1])*10), int(step[2]), int(step[3])
        if not tick < takeoff['56'] < climbed['56'] <= tick + 15:
            return False
        gaps = [(tracks['56'][t][0] - fx)**2 + (tracks['56'][t][1] - fy)**2
                for t in range(tick, takeoff['56'])]
        print('entry tick', tick, 'squared distances to foot', gaps)
        if gaps[0] <= 32**2 or min(gaps) > 8**2 or any(a < b for a, b in zip(gaps, gaps[1:])):
            return False
        if notch:
            events = re.findall(r'CI_NOTCH ent (\d+) t (\S+) rear (\d+) other (\d+)', chase)
            if not events or events[0][0] != '63' or events[0][2:] != ('57', '58'):
                return False
            start = round(float(events[0][1])*10)
            trio = ('57', '58', '63')
            after = {e: [t for t in hits.get(e, []) if t > start and feet.get((e, t), ('', ''))[1] == '1'
                         and abs(tracks[e][t][2] + 135) <= 2] for e in trio}
            print('notch', events, 'grounded strikes', {e: ts[:2] for e, ts in after.items()})
            if (len(events) != 1 or any(len(ts) < 2 for ts in after.values()) or
                    after['57'][0] > start + 15 or hits['57'][0] <= start or
                    any(not any(500 <= t <= 540 for t in hits[e]) for e in (attackers - {'56'}) | {'57'}) or
                    tracks['57'][after['57'][0]][1] - tracks['57'][start][1] < 8):
                return False
    if bank:
        fallen = sorted(e for e, track in tracks.items() if any(z < -280 for x, y, z in track.values()))
        # The console acknowledges the relocation after the first chase command.
        last = {e: (int(x), int(y), int(z)) for e, x, y, z in re.findall(
            r'CI_POS ent (\d+) t \S+ at \((-?\d+) (-?\d+) (-?\d+)\)', before)}
        rear = {e for e, (x, y, z) in last.items() if 40 <= x <= 128 and -586 <= y <= -566
                and -212 <= z <= -200}
        approach = {e for e, t in re.findall(r'CI_MANTLE_APPROACH ent (\d+) t (\S+)', text)
                    if e in tracks and round(float(t)*10) >= min(tracks[e]) - 1}
        advanced = {e for e in rear & approach if any(-32 <= x <= 200 and y <= -665 and z >= -202
                    for x, y, z in tracks[e].values())}
        print('canal', fallen, 'rear', sorted(rear), 'reached ledge', sorted(advanced))
        if fallen or len(advanced) < 2 or any(max(p) - min(p) + 1 != len(p) for p in tracks.values()):
            return False
        if queue:
            upstairs = {e for e, trail in tracks.items() if all(t in trail and trail[t][1] <= -696 and
                        abs(trail[t][2] + 135) <= 2 and feet.get((e, t), ('', ''))[1] == '1'
                        for t in range(430, 451))}
            bypass = set()
            for e, t, peer in re.findall(r'CI_MANTLE_QUEUE ent (\d+) t (\S+) peer (\d+)', chase):
                tick = round(float(t)*10)
                if e not in advanced or e not in climbed or not 0 < climbed[e] - tick <= 25:
                    continue
                x, y, z = tracks[e][tick]
                if abs(y + 688) <= 10 and tracks[peer][tick][2] - z > 40 and any(
                        abs(nx - x) >= 64 and abs(nz - z) <= 2 and abs(ny - y) <= 10
                        for step, (nx, ny, nz) in tracks[e].items() if tick < step < climbed[e]):
                    bypass.add(e)
            print('upstairs t43-45', sorted(upstairs), 'passed queue', sorted(bypass))
            if not bypass or len(upstairs) < 9 or not rear <= upstairs:
                return False
            if link:
                # Match the last plan to the actual lift, not a later
                # position at the same height or an unrelated climb.
                plans = {}
                for e, t, fx, fy in re.findall(
                        r'CI_NAV_MANTLE ent (\d+) t (\S+) via .*? foot \((-?\d+) (-?\d+) ', chase):
                    tick = round(float(t)*10)
                    x, y, z = tracks[e][tick]
                    if (x - 96)**2 + (y + 768)**2 > 192**2 and z <= -195:
                        plans[e] = tick, int(fx), int(fy)
                linked = {}
                for e, (tick, fx, fy) in plans.items():
                    if e not in takeoff or takeoff[e] < tick:
                        continue
                    x, y, _ = tracks[e][takeoff[e]]
                    if (x - fx)**2 + (y - fy)**2 <= 16**2:
                        linked[e] = climbed[e]
                # The original nine in this fixed formation must not be
                # traded for newcomers blocked on an occupied approach.
                attackers = {'54', '56', '58', '59', '61', '63'}
                lost = (attackers | {'55', '57', '60'}) - upstairs
                print('routed landings', linked, 'settled', len(settled), 'lost', sorted(lost),
                      'lost contact', sorted(attackers - hits.keys()))
                if (linked.keys() != {'53', '62', '64'} or len(settled) != 12 or lost or
                        not attackers <= hits.keys() or len(upstairs) < 10 or
                        not any(plans[e][1] < 0 for e in linked) or not any(plans[e][1] > 192 for e in linked)):
                    return False
        if settling:
            pending = {e for e, t in re.findall(r'CI_MANTLE_APPROACH ent (\d+) t (\S+) .* settling 1', text)
                       if e in rear and round(float(t)*10) == min(tracks[e]) - 1}
            print('approached before target grounded', sorted(pending))
            if not advanced <= pending:
                return False
    if tie:
        pairs = []
        for lead, t, peer in re.findall(r'CI_SHOULDER_TIE ent (\d+) t (\S+) peer (\d+)', chase):
            tick = round(float(t)*10)
            step = re.search(rf'CI_SHOULDER ent {lead} t {re.escape(t)} .* follower (\d+)', chase)
            if not step or step[1] not in climbed or climbed[step[1]] > tick:
                continue
            if all(any(tick < h <= tick + 15 for h in hits.get(e, [])) for e in (lead, step[1], peer)):
                pairs.append((lead, step[1], peer, tick))
        print('shoulder lead, follower, tied peer, tick', pairs)
        if not pairs:
            return False
    if lane:
        released = set()
        for e, t, peer in re.findall(r'CI_MANTLE_LANE ent (\d+) t (\S+) peer (\d+)', chase):
            tick = round(float(t)*10)
            if e not in contacts or peer not in tracks or tick not in tracks[e] or tick not in tracks[peer]:
                continue
            x, y, z = tracks[e][tick]
            px, py, pz = tracks[peer][tick]
            if abs(px - x) >= 32 or pz - z < 40 or abs(y + 688) > 10 or not 0 < climbed[e] - tick <= 25:
                continue
            if any(abs(nx - x) >= 32 and abs(nz - z) <= 2 and abs(ny - y) <= 10
                   for step, (nx, ny, nz) in tracks[e].items() if tick < step < climbed[e]):
                released.add(e)
        print('released', sorted(released))
        if not released or len(hits) < 6:
            return False
    return (len(tracks) == 12 and all(max(track) >= 450 for track in tracks.values()) and
            not snaps and peak >= 2 and len(climbed) >= 3 and len(contacts) >= 2)


if __name__ == '__main__':
    tie = sys.argv[1:2] == ['--tie']
    settling = sys.argv[1:2] == ['--settling']
    edge_exit = sys.argv[1:2] == ['--edge-exit']
    link = edge_exit or sys.argv[1:2] == ['--link']
    queue = link or sys.argv[1:2] == ['--queue']
    bank = settling or queue or sys.argv[1:2] == ['--bank']
    contact = sys.argv[1:2] == ['--entry']
    notch = sys.argv[1:2] == ['--notch']
    crest_guard = sys.argv[1:2] == ['--crest']
    release = sys.argv[1:2] == ['--release']
    short_edge = crest_guard or sys.argv[1:2] == ['--short-edge']
    wall = short_edge or sys.argv[1:2] == ['--wall']
    ground = sys.argv[1:2] == ['--wall-ground']
    entry = contact or notch or sys.argv[1:2] == ['--entry-approach']
    lane = tie or bank or entry or sys.argv[1:2] == ['--lane']
    paths = sys.argv[2:] if lane or wall or ground or release else sys.argv[1:]
    raise SystemExit(not paths or not all([check(Path(p), lane, tie, bank, settling, queue, link, entry, contact,
                                                  notch, wall, ground, short_edge, edge_exit, crest_guard, release)
                                           for p in paths]))
