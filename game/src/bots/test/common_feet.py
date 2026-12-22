#!/usr/bin/python3
"""Check the common_floors.cfg flat approach with om_botdebug 5 and
om_survival_common_feet 1. Compare both sides of the shuffle/attack blend.
Distances are relative to the bottom of the moving hull, not world zero.
Use --overarm for the slash/overarm roster without side swipes.
For --preview run the common_upper.py scenario with om_botdebug 5 and
no feet override. Include the first crouch-to-stride blend and the fight.
"""
import argparse
import math
import re
import sys
from collections import defaultdict
from pathlib import Path


def check(path, overarm=False, preview=False):
    text = Path(path).read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search('ERROR:|SnapPosition|Segmentation fault', text):
        return False
    samples = defaultdict(list)
    seen = defaultdict(set)
    for ent, t, anim, bolt, left, right in re.findall(
            r'CI_FEET ent (\d+) t (\S+) anim (\S+) ground 1 floor \S+ lift \S+ bolt (\S+) heels (\S+) (\S+)', text):
        tick = round(float(t) * 10)
        if not preview and not 110 <= tick <= 190:
            continue
        g, l, r = map(float, (bolt, left, right))
        if not all(map(math.isfinite, (g, l, r))):
            return False
        samples[anim].append((g, min(l, r)))
        seen[ent].add(tick)
    if preview:
        ok = ('execing menus/om_survival_preview.cfg' in text and
              set(seen) == {'62', '63', '64'} and set(range(115, 126)) <= seen['62'] and
              all(max(ticks) >= 490 for ticks in seen.values()))
    else:
        ok = len(seen) == 4 and all(set(range(138, 150)) <= seen[e] for e in ('62', '63'))
    for anim, rows in sorted(samples.items()):
        ground, heels = zip(*rows)
        print(path, anim, len(rows), 'anchor', min(ground), max(ground), 'lower heel', min(heels), max(heels))
        ok &= max(map(abs, ground)) <= 0.5 and min(heels) >= 0
    if preview:
        return (ok and {'cch_a_fwd_p_2', 'cch_r_n_pk_n', 'std_mslash_n_kp_n'} <= samples.keys()
                and not {'std_ashuffle_n_p_a', 'std_trun_n_a_n'} & samples.keys())
    second = 'std_tknife_n_k_a' if overarm else 'std_rswipe_n_k_n'
    return ok and {'std_ashuffle_n_p_a', 'std_mslash_n_kp_n', second} <= samples.keys()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--overarm', action='store_true')
    mode.add_argument('--preview', action='store_true')
    parser.add_argument('logs', nargs='+')
    args = parser.parse_args()
    sys.exit(not all([check(path, args.overarm, args.preview) for path in args.logs]))
