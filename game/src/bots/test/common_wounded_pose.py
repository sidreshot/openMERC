#!/usr/bin/python3
"""Compare matched nycctf1 preview shots, om_botdebug 6, g3_debug/om_shotdebug 1.

Use the common_menu_gaits spot, aim -100 15 at t10.8, fire t15.30–15.56,
godmode, t24 quit. Check actual entry zone and server ticks before comparing.
"""
import argparse
import math
from pathlib import Path
import re


def check(before, after):
    old, new = (p.read_text(errors='replace') for p in (before, after))
    for log in (old, new):
        if 'ShutdownGame' not in log or re.search(r'ERROR:|SnapPosition|couldn.t play animation|overflow', log):
            raise ValueError('incomplete run or engine error')
        if not re.search(r'^G3 hit 64\(player\) by 1 .*mod 3 .*hp 100$', log, re.M) or not re.search(
                r'^OMBULLET player .* hp 100->[1-9]\d? mesh 1$', log, re.M):
            raise ValueError('missing nonlethal shot on the lead runner')
    for event in ('G3 zones', 'OMBULLET player', 'CI_POS', 'CI_FRAME', 'CI_WIND', 'CI_HIT'):
        pattern = rf'^{event} .*'
        rows = re.findall(pattern, old, re.M)
        if not rows or rows != re.findall(pattern, new, re.M):
            raise ValueError(f'{event} missing or changed')
        print(event, len(rows))
    def poses(log):
        return dict(re.findall(r'^CI_FEET ent 64 t (\S+) anim (\S+)', log, re.M))
    a, b = poses(old), poses(new)
    bad = {'std_trun_n_a_n', 'std_ashuffle_n_p_a'}
    wound = [t for t in a if a[t] in bad]
    if len(wound) < 30 or not bad.issubset(a.values()) or a.keys() != b.keys():
        raise ValueError('need comparable sustained limp with motion and stop')
    if bad.intersection(b.values()):
        raise ValueError('legacy tactical run / aiming shuffle after damage')
    if any(a[t] != b[t] for t in a if t not in wound):
        raise ValueError('animation changed outside the wound')
    walk = {'std_wnormal_n_pk_a', 'std_waim_fwd_p_2'}
    rest = {'std_istand_n_a_n', 'std_a_dwn_p_2'}
    clips = {b[t] for t in wound}
    if not clips <= walk | rest or not clips & walk or not clips & rest:
        raise ValueError(f'missing low-arm walk or rest: {clips}')
    if not any(float(t) > float(wound[-1]) for t in b):
        raise ValueError('no recovery sample')
    print('wound', wound[0], wound[-1], len(wound), 'ticks', sorted(clips))
    # This preview has no passive walkers. Only the wounded actor walks.
    pattern = r'^CI_SLOUCH gait \d+ walk 1 pitch \S+ drop (\S+) (\S+) us '
    arms = re.findall(pattern, new, re.M)
    if re.search(pattern, old, re.M) or len(arms) < 8:
        raise ValueError('need a rendered walk isolated to the wound')
    drops = [float(value) for pair in arms for value in pair]
    if not all(math.isfinite(d) and d >= 0.75 for d in drops):
        raise ValueError('raised elbow during wound walk')
    print('walk passes', len(arms), 'minimum elbow drop', min(drops))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before', type=Path)
    parser.add_argument('after', type=Path)
    args = parser.parse_args()
    check(args.before, args.after)
