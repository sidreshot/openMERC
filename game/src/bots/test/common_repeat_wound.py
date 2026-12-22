#!/usr/bin/python3
"""Double shot at the nycctf1 Preview doorway (pack, series, contact, jamb,
upright, leg_wound and wounded_pose on). Same spot as common_wounded_pose,
om_botdebug 7, +attack t15.29, -attack t15.74, heretic, quit t29.
Check server shots at 16.60/17.00 (shift the input earlier as needed).
Use --rendered for the side camera at 262 466 89 12 175, --move for
cmd omsetpos 114 160 25 90 0 at t21 or --evade at t19.60 (between windup
and contact). Check the actual shots, not client FPS.
"""
import argparse
import math
from pathlib import Path
import re


def check(path, rendered, move, evade=False):
    text = path.read_text(errors='replace')
    if not all(token in text for token in ('ShutdownGame', 'godmode ON', 'execing menus/om_survival_preview.cfg')) or re.search(
            r'ERROR:|SnapPosition|couldn.t play animation|overflow', text):
        raise ValueError('incomplete preview run')
    shots = re.findall(r'^G3 hit 64\(player\) by 1 .* mod 3 .* hp (\d+)$', text, re.M)
    damage = re.findall(r'^OMBULLET player .* hp (\d+)->(\d+) mesh 1$', text, re.M)
    if (shots != ['100', '78'] or text.count('OMBULLET ') != 2 or
            re.findall(r'^CI_NOISE ent 64 kind 1 target 1 t (\S+)', text, re.M) != ['16.60', '17.00'] or
            damage != [('100', '78'), ('78', '33')] or
            re.findall(r'^G3 zones (\d+) exit', text, re.M) != ['16', '15']):
        raise ValueError('expected two nonlethal mesh hits on runner 64')
    first, moved, rest = text.partition('omsetpos 114.0 160.0')
    if (move or evade) != bool(moved):
        raise ValueError('incorrect survivor movement')
    poses = re.findall(r'^CI_FEET ent 64 t (\S+) anim (\S+)', text, re.M)
    walk = [float(t) for t, clip in poses if clip in ('std_waim_fwd_p_2', 'std_wnormal_n_pk_a')]
    if len(walk) < 20 or min(walk) < 17 or any(clip in ('std_trun_n_a_n', 'std_ashuffle_n_p_a') for _, clip in poses):
        raise ValueError('missing sustained walk or legacy wound pose')
    if rendered:
        arms = re.findall(r'^CI_SLOUCH gait 1 walk 1 pitch \S+ drop (\S+) (\S+) us ', first, re.M)
        drops = [float(d) for pair in arms for d in pair]
        if len(arms) < 8 or not all(math.isfinite(d) and d >= 0.75 for d in drops):
            raise ValueError('missing rendered walk or raised elbow')
        if re.search(r'^CI_HEIGHT gait \d+ duck 0 clip cch_', text, re.M):
            raise ValueError('crouch clip without duck command')
        print('walk passes', len(arms), 'minimum elbow drop', min(drops))
    def ticks(event, log):
        return [round(float(t)*10) for t in re.findall(rf'^CI_{event} ent 64 target 1 t (\S+)', log, re.M)]
    hits, winds = ticks('HIT', first), ticks('WIND', first)
    gaps = [float(d) for d in re.findall(r'^CI_FRAME ent 64 state \w+ t 2[1-5]\.\d+ dist (\S+) .* target 1$', first, re.M)]
    print(path.parent.name, 'walk ticks', len(walk), 'hits', hits, 'max gap', max(gaps, default=None))
    clear = {round(float(t)*10) for t, dist in re.findall(
        r'^CI_JAMB ent 64 t (\S+) dist (\S+) clear 1$', first, re.M) if float(dist) <= 48}
    if evade:
        # The client can print omsetpos after the server has resolved the swing.
        # Check the server tick and require a new, close windup before any hit.
        contact = ticks('HIT', text)
        close = {round(float(t)*10) for t, dist in re.findall(
            r'^CI_WIND ent 64 target 1 t (\S+) anim \S+ dist (\S+)', text, re.M) if float(dist) <= 48}
        chase = re.search(r'^CI_FRAME ent 64 state chase t 20\.80 dist (\S+) .* target 1$', text, re.M)
        if (207 not in clear or 207 not in close or 208 not in ticks('MISS', text) or
                not chase or not float(chase[1]) > 120 or not contact or
                contact[0] <= 209 or contact[0]-1 not in close):
            raise ValueError('expected a cancelled swing, pursuit and fresh close contact')
        print('evaded at', chase[1], 'next contact tick', contact[0])
        return
    if not hits or not 200 <= hits[0] <= 215 or any(t-1 not in winds for t in hits):
        raise ValueError('no timely contact after injury or missing windup')
    if hits[0]-1 not in clear or hits[0] not in clear:
        raise ValueError('need clear hand sweep at windup and impact')
    if move:
        chase = re.search(r'^CI_FRAME ent 64 state chase t (\S+) dist (\S+) .* target 1$', rest, re.M)
        later = ticks('HIT', rest)
        if not chase or float(chase[2]) <= 120 or not later or later[0] <= float(chase[1])*10:
            raise ValueError('failed to reacquire fleeing survivor')
        print('chase distance', chase[2], 'next contact tick', later[0])
    elif len(gaps) < 10 or max(gaps) > 64 or hits[-1] < 270:
        raise ValueError('left a reachable stationary target')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--rendered', action='store_true')
    movement = parser.add_mutually_exclusive_group()
    movement.add_argument('--move', action='store_true')
    movement.add_argument('--evade', action='store_true')
    parser.add_argument('logs', nargs='+', type=Path)
    args = parser.parse_args()
    for log in args.logs:
        check(log, args.rendered, args.move, args.evade)
