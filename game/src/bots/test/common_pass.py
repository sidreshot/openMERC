#!/usr/bin/python3
"""Check the nycctf1 double-shot approach in common_repeat_wound.py.
Enable om_survival_common_pass 1 before the preview. Require one continuous
pass, not arrival after a reversal or after switching sides at the sill.
Use --door with om_survival_common_pass_exit 1 and om_botdebug 7 to check
the last step and both attackers through contact.
For --single, fire from t15.36 to t15.62 (one hit at 16.70).
For --delayed, the first shot lands one tick later, the second at 17.00.
For --lag, enable om_survival_common_inside 1 and fire at t15.33–15.72.
The second shot lands at 17.10 without a mesh hit.
Add --evade to --lag with om_survival_common_limp_follow 1 and move the
survivor with cmd omsetpos 114 160 25 90 0 at t18.80 during #63's swing.
Add --short with om_survival_common_short_flank 1 to check the final approach.
With --late the same move arrives one server tick after the dodge window.
"""
import argparse
import math
from pathlib import Path
import re


def approach(path, door=False, single=False, delayed=False, lag=False, evade=False, short=False, late_move=False):
    text = path.read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search('ERROR:|SnapPosition|overflow', text):
        raise ValueError('incomplete run')
    times = ['16.70'] if single else ['16.70' if delayed or lag else '16.60', '17.10' if lag else '17.00']
    shots = [('100->78', '1'), ('78->33', '0' if lag else '1')]
    if (re.findall(r'^CI_NOISE ent 64 kind 1 target 1 t (\S+)', text, re.M) != times or
            re.findall(r'^G3 zones (\d+) exit', text, re.M) != (['16'] if single or lag else ['16', '15']) or
            re.findall(r'^OMBULLET player .* hp (\S+) mesh (\d+)$', text, re.M) != shots[:len(times)]):
        raise ValueError('wrong wound fixture')
    tracks = {'62': {}, '63': {}, '64': {}}
    for ent, time, x, y in re.findall(r'^CI_POS ent (6[234]) t (\S+) at \((-?\d+) (-?\d+) ', text, re.M):
        tracks[ent][round(float(time)*10)] = (int(x), int(y))
    fast, slow = tracks['63'], tracks['64']
    end = next((t for t in range(169, 204) if fast[t][1] >= 500), None)
    if not end:
        raise ValueError('no exit from approach')
    steps = range(170, end + 1)
    reverse = sum(max(0, fast[t-1][1] - fast[t][1]) for t in steps)
    # Turning back toward the doorway after clearing the shoulder is normal.
    # Measure changes of direction before committing to the passing side.
    peak = max(steps, key=lambda t: fast[t][0])
    left = sum(max(0, fast[t-1][0] - fast[t][0]) for t in range(170, peak+1))
    contact = 200 if evade else 207 if single else 204
    late = sum(max(0, fast[t-1][1] - fast[t][1]) for t in range(end+1, contact))
    passes = [t for t in steps if fast[t-1][1] <= slow[t-1][1] and fast[t][1] > slow[t][1]]
    print(path.parent.name, 'reverse', reverse, 'left', left, 'passes', passes, 'exit', end, 'door retreat', late)
    if reverse > 2 or left > 8 or len(passes) != 1 or fast[end][1] <= slow[end][1]:
        raise ValueError('backtracking, wrong flank or failed overtake')
    if door and (late or any(fast[t][1] <= slow[t][1] for t in range(end, contact))):
        raise ValueError('runner backed up or lost the lead before contact')
    if door:
        # CI_POS truncates coordinates. Check sub-unit reversals as well.
        stride = {round(float(t)*10): float(y) for t, y in re.findall(
            r'^CI_STRIDE ent 63 t (\S+) speed \S+ y (\S+)', text, re.M)}
        if not all(stride[t] >= stride[t-1] for t in range(end, contact)):
            raise ValueError('runner reversed at the sill')
        print('door Y', [stride[t] for t in range(end-1, contact)])
    if lag:
        if re.findall(r'^G3 hit 64\(player\) by 1 .* mod 3 .* hp (\d+)$', text, re.M) != ['100', '78']:
            raise ValueError('both shots must hit the walker')
        # While the runner takes the outside, the walker must not cut
        # across behind it or take a sprint-sized step on an injured leg.
        for t in range(passes[0]+1, 201 if evade else 208):
            x, y = slow[t]
            px, py = slow[t-1]
            if y < py or (x-px)**2 + (y-py)**2 > 9**2 or x >= fast[t][0]:
                raise ValueError(f'walker lost its lane or lurched at tick {t}')
    if evade:
        result = 'HIT' if late_move else 'MISS'
        if ('omsetpos 114.0 160.0' not in text or 'CI_WIND ent 63 target 1 t 19.90 ' not in text or
                f'CI_{result} ent 63 target 1 t 20.00 ' not in text or
                (late_move and 'CI_STATE ent 64 chase t 20.10' not in text)):
            raise ValueError(f'expected {result} on the first swing')
        # Leg hit at 16.70: no sprint-sized command before the six-second limp expires.
        steps = [math.dist(slow[t-1], slow[t]) for t in range(201, 228)]
        # Only count lateral travel before the final pack detour.
        sideways = sum(abs(slow[t][0] - slow[t-1][0]) for t in range(201, 226))
        print('peak injured step', round(max(steps), 2), 'sideways', sideways, 'return Y', slow[227][1])
        if max(steps) > 9 or sideways > 20 or slow[227][1] > slow[200][1]-130:
            raise ValueError('walker sprinted or stalled during pursuit')
    if short:
        # From the blocked approach through the first settled contact, not just
        # until a ray clears the front rank. The survivor stands at (114, 160).
        path_xy = [slow[t] for t in range(225, 239)]
        travel = sum(map(math.dist, path_xy, path_xy[1:]))
        wide = max(abs(x-114) for x, y in path_xy)
        # CI_POS truncates 174.875 -> 175.000 into a whole unit. Allow one
        # PMove quantum of settle after impact, never during the approach.
        y8 = {round(float(t)*10): round(float(y)*8) for t, y in re.findall(
            r'^CI_STRIDE ent 64 t (\S+) speed \S+ y (\S+)', text, re.M)}
        impact = re.search(r'^CI_HIT ent 64 target 1 t (\S+)', text, re.M)
        if not impact:
            raise ValueError('no contact after flank')
        tick = round(float(impact[1])*10)
        retreat = sum(max(0, y8[t]-y8[t-1]) for t in range(226, 239))
        print('flank travel', round(travel, 1), 'max lateral', wide, 'retreat', retreat/8)
        if wide > 60 or travel > 210 or retreat > 1 or any(y8[t] > y8[t-1] for t in range(226, min(239, tick+1))):
            raise ValueError('wide hook or retreat behind front rank')
        for t, (x, y) in enumerate(path_xy, 225):
            for peer in (fast, tracks['62']):
                if max(abs(x-peer[t][0]), abs(y-peer[t][1])) < 31:
                    raise ValueError(f'crossed a front-rank hull at tick {t}')
    # The runner, not the wounded walker, can now reach the right jamb first.
    # Keep common_repeat_wound.py on the switch-off control for the pinned leg.
    for ent in (63, 64):
        winds = {round(float(t)*10) for t in re.findall(rf'^CI_WIND ent {ent} target 1 t (\S+)', text, re.M)}
        hits = [round(float(t)*10) for t in re.findall(rf'^CI_HIT ent {ent} target 1 t (\S+)', text, re.M)]
        if late_move and ent == 63:
            if hits[:2] != [200, 216] or 199 not in winds:
                raise ValueError('late move lost initial contact or pursuit')
        elif evade and hits and hits[0] <= 200:
            raise ValueError('hit during dodge')
        deadline = 250 if evade and ent == 64 else 215
        if short and ent == 64:
            deadline = 236
        if not hits or hits[0] > deadline or hits[-1] < 270 or any(t-1 not in winds for t in hits):
            raise ValueError(f'{ent}: missing windup or sustained contact')
        print(ent, 'first and last hit', hits[0], hits[-1])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--door', action='store_true', help='require a clean exit through the jamb')
    shots = parser.add_mutually_exclusive_group()
    shots.add_argument('--single', action='store_true', help='use the single-shot approach')
    shots.add_argument('--delayed', action='store_true', help='first hit at 16.70 rather than 16.60')
    shots.add_argument('--lag', action='store_true', help='both hits one tick later')
    parser.add_argument('--evade', action='store_true', help='turn around during the first swing')
    parser.add_argument('--short', action='store_true', help='bound the flank around two attackers')
    parser.add_argument('--late', action='store_true', help='move after the runner lands the first hit')
    parser.add_argument('logs', nargs='+', type=Path)
    args = parser.parse_args()
    if args.evade and not args.lag:
        parser.error('--evade needs --lag')
    if args.short and not args.evade:
        parser.error('--short needs --evade')
    if args.late and not args.evade:
        parser.error('--late needs --evade')
    for log in args.logs:
        approach(log, args.door, args.single, args.delayed, args.lag, args.evade, args.short, args.late)
