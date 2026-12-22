#!/usr/bin/python3
"""Check common_floors.cfg with om_survival_common_windup 1 and om_botdebug 4.
Use --damage without heretic and/or --dodge with the first move at t12.5
instead of t20 (fixedtime 100000, common_alert_ticks 1, four pursuers).
At t12.6 use --damage alone: contact should already have occurred.
Default checks every model. --timing-only still reports repeated clips.
For the four-model early move, use --alt-swipe with om_survival_common_alt_swipe 1.
Use --overarm for the slash/overarm roster without side swipes.
Use --series with om_survival_common_series 1 on the four-pursuer run;
quit at t53.3, since t53 cuts off the final one-tick windup.
Use --stride on the t20 move with om_survival_common_mobile 1: the
first swing starts outside body contact on an open, level approach.
"""
import argparse
import re
import sys
from collections import Counter
from pathlib import Path


def check_series(text):
    # Count actual contacts, not requested moves. A dodge or loss of the
    # strike line can cut a string short, but must not carry it forward.
    active, last, ended = {}, {}, {}
    lengths = Counter()
    resumes = 0
    for kind, ent, state, time in re.findall(
            r'CI_(HIT|WIND|STATE) ent (\d+) (target 1|\w+) t ([\d.]+)', text):
        tick = round(float(time) * 10)
        if kind == 'STATE':
            if state == 'attack':
                if tick < ended.get(ent, -9) + 9:
                    return False
                active[ent] = 0
            else:
                count = active.pop(ent, 0)
                if state == 'chase' and last.get(ent) == tick:
                    if count not in (2, 3):
                        return False
                    lengths[count] += 1
                    ended[ent] = tick - 1  # first tick of the finishing swing
            continue
        if ent not in active:
            return False
        if kind == 'WIND':
            if active[ent] and tick != last[ent] + 7:
                return False
            resumes += tick == ended.pop(ent, -9) + 9
        else:
            last[ent] = tick
            active[ent] += 1
            if active[ent] > 3:
                print('unbroken attack', ent, time)
                return False
    print('completed series', dict(lengths), 'immediate restarts in reach', resumes)
    return min(lengths[2], lengths[3], resumes) > 0


def check(log, damage, dodge, timing_only, alt_swipe=False, series=False, stride=False, overarm=False):
    text = Path(log).read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search('ERROR:|SnapPosition|Segmentation fault', text):
        return False
    if series and not check_series(text):
        return False
    if stride:
        # CI_WIND fwd is the command BEFORE Finalize. Measure the actual
        # remaining gap in the first PMove sample after contact instead.
        start = re.search(r'CI_WIND ent (\d+) target 1 t ([\d.]+) anim \S+ dist ([\d.]+)', text)
        if not start or float(start[3]) < 80:
            return False
        after = re.search(r'CI_FRAME ent ' + start[1] + r' state (?:attack|chase) t ([\d.]+) dist ([\d.]+) .* target 1\b',
                          text[start.end():])
        if not after or not 0 < float(after[1]) - float(start[2]) <= 0.31:
            return False
        print(log, 'first swing', start[1], 'gap', start[3], '->', after[2])
        if not 0 <= float(after[2]) <= float(start[3]) - 32:
            return False
    events = re.findall(r'CI_(WIND|MISS|HIT) ent (\d+) target (\d+) t ([\d.]+) (.*)', text)
    pending = {}
    prev = {}
    hits = Counter()
    clips = Counter()
    repeats = Counter()
    misses = moving = pairs = 0
    first = None
    for kind, e, target, time, info in events:
        tick = round(float(time) * 10)
        if kind == 'WIND':
            data = re.fullmatch(r'anim (\S+) dist ([\d.]+) speed ([\d.]+) fwd (-?\d+)', info)
            if not data or e in pending or float(data[2]) > 120 or target != '1':
                return False
            clip = data[1]
            if alt_swipe or overarm:
                alternate = 'std_tknife_n_k_a' if overarm or e == '61' else 'std_rswipe_n_k_n'
                expected = alternate if prev.get(e, (0, None))[1] == 'std_mslash_n_kp_n' else 'std_mslash_n_kp_n'
                if clip != expected:
                    print(log, 'unexpected swing', e, time, clip, 'expected', expected)
                    return False
            if e in prev:
                last, old = prev[e]
                if tick - last < 8:
                    print(log, 'bad interval', e, time, prev[e], clip)
                    return False
                if old == clip:
                    repeats[e] += 1
                pairs += tick - last == 8
            prev[e] = tick, clip
            pending[e] = tick, target
            clips[clip] += 1
            moving += float(data[3]) > 150 and int(data[4]) > 0
            continue
        if pending.pop(e, None) != (tick - 1, target):
            print(log, 'strike without a one-tick windup', e, time)
            return False
        first = first or (kind, e, time)
        if kind == 'MISS':
            misses += 1
        else:
            if damage and not hits and info != 'damage 30':
                return False
            hits[e] += 1
    print(log, 'clips', dict(clips), 'moving starts', moving, 'hits', dict(hits),
          'misses', misses, '0.8s pairs', pairs, 'first', first,
          'repeated clips', dict(repeats), 'pending', pending)
    # In a lethal run a different bot can start winding up on the killing
    # tick. Intermission then stops Bot_Think before that contact is due.
    if pending and not (damage and kind == 'HIT' and 'ALL SURVIVORS ARE DOWN' in text and
                        all(start == tick for start, _ in pending.values())):
        return False
    if not moving or not pairs or not first or first[0] != ('MISS' if dodge else 'HIT'):
        return False
    second = {'std_tknife_n_k_a'} if overarm else {'std_mswipe_n_kp_b', 'std_rswipe_n_k_n'}
    if not timing_only and (repeats or 'std_mslash_n_kp_n' not in clips or not set(clips) & second):
        return False
    if alt_swipe and (clips['std_tknife_n_k_a'] < 2 or set(prev) != {'61', '62', '63', '64'}):
        return False
    if alt_swipe and dodge:
        # The overarm clip ends in a neutral pose. Before the next slash
        # the stationary fighter should be hunched, not aiming a pistol.
        swings = text.split('CI_WIND ent 61 target 1 ')
        between = swings[2]
        poses = re.findall(r'OMMOVE Princess .* anim (\S+)', between)
        if 'std_tknife_n_k_a' not in poses or poses[-1] != 'cch_a_fwd_p_2':
            print(log, 'missing recovery after second swing', poses)
            return False
    if dodge and 'omsetpos 320.0 -704.0' not in text:
        return False
    if damage:
        return 'godmode ON' not in text and 'ZOMBIE WINS' in text and sum(hits.values()) >= 2

    return len(hits) == 4 and min(hits.values()) >= 2 and 'godmode ON' in text


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--damage', action='store_true')
    parser.add_argument('--dodge', action='store_true')
    parser.add_argument('--timing-only', action='store_true')
    roster = parser.add_mutually_exclusive_group()
    roster.add_argument('--alt-swipe', action='store_true')
    roster.add_argument('--overarm', action='store_true')
    parser.add_argument('--series', action='store_true')
    parser.add_argument('--stride', action='store_true')
    parser.add_argument('logs', nargs='+')
    args = parser.parse_args()
    sys.exit(not all([check(path, args.damage, args.dodge, args.timing_only, args.alt_swipe, args.series, args.stride, args.overarm)
                      for path in args.logs]))
