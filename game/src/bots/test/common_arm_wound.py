#!/usr/bin/python3
"""Compare common_stagger.cfg off/on om_survival_common_arm_wound.
Remove the t14.7 move, aim 174 9 at t10.8, shoot t14.1–14.4, quit t23.5.
Use fixedtime 100000, default toughness, botdebug 6. For --render enable gaze,
claws and run_clock; set sprint 2 and feral 1 at t14.5 and render t14.6–22.7.
Alternatively 16667, aim 162 10: check the wound at server t15.50; a shot
one tick earlier hits the torso. Use --unchanged for torso or toughness 4.
For --damage right aim 170 4 (left: 174 9), fixedtime 100000. Move the
heretic toggle from t10.7 to t15.6: take the first strikes unprotected,
then survive long enough to check recovery. Keep common_balance off.
"""
import argparse
from pathlib import Path
import re


def check(control, trial, render, unchanged, damage=None):
    zones = re.findall(r'G3 zones (\d+) exit', trial)
    hurt = re.findall(r'CI_HURT ent (\d+) target 1 t (\S+)', trial)
    if len(zones) != 1 or len(hurt) != 1 or trial.count('OMBULLET ') != 1:
        raise ValueError('expected a single wound')
    ent, start = hurt[0]

    def events(text):
        if 'ShutdownGame' not in text or re.search('ERROR:|SnapPosition|ZOMBIE WINS', text):
            raise ValueError('incomplete run')
        rows = re.findall(r'^(?:CI_(?:POS|FRAME|HIT|MISS|STATE|HURT|WIND)|OMBULLET|G3 zones) .*', text, re.M)
        return [re.sub(r' anim \S+', '', row) if not unchanged and row.startswith(f'CI_WIND ent {ent} ')
                else row for row in rows]

    if events(control) != events(trial):
        raise ValueError('shot, movement or combat changed')
    winds = rf'CI_WIND ent {ent} target 1 t (\S+) anim (\S+)'
    old = re.findall(winds, control)
    new = re.findall(winds, trial)
    if len(re.findall(rf'CI_HIT ent {ent} target 1 ', trial)) < 3:
        raise ValueError('missing follow-up hits')
    if unchanged:
        if len(set(clip for _, clip in new)) < 2:
            raise ValueError('missing alternation')
        print('actor', ent, 'entry', zones[0], 'unchanged swings', len(new))
        return
    good = {'9': 'std_tknife_n_k_a', '11': 'std_tknife_n_k_a',
            '10': 'std_mslash_n_kp_n', '12': 'std_mslash_n_kp_n'}.get(zones[0])
    if not good:
        raise ValueError('not an arm wound')
    changed = [(t, clip) for (t, clip), (_, prev) in zip(new, old) if clip != prev]
    early = [(t, clip) for t, clip in new if 0 <= float(t) - float(start) < 2]
    late = [(t, clip) for t, clip in new if float(t) - float(start) >= 7]
    print('actor', ent, 'entry', zones[0], 'required', good, 'early', early, 'changed', changed, 'late', late)
    if len(early) < 2 or not changed or any(clip != good for _, clip in early + changed):
        raise ValueError('attacked with injured arm or missing control contrast')
    if len(set(clip for _, clip in late)) != 2 or late != old[-len(late):]:
        raise ValueError('did not resume alternating')
    if damage:
        if zones[0] != {'right': '9', 'left': '12'}[damage] or not re.search(
                r'OMBULLET player .* hp 100->78 mesh 1', trial):
            raise ValueError('wrong entry wound or health loss')
        hits = re.findall(rf'CI_HIT ent {ent} target 1 t (\S+) damage (\d+)', trial)
        for t, _ in early[:2]:
            if (f'{float(t) + .1:.2f}', '30') not in hits:
                raise ValueError(f'missing unprotected hit by {ent} after windup {t}')
        print('injury', damage, 'first hits', hits[:2])
    if render:
        poses = re.findall(rf'CI_CLAW ent {ent} clip (\S+) play (\S+) age (\S+) phase \S+ reach (\S+) (\S+)', trial)
        for t, clip in dict.fromkeys(changed + (early[:2] if damage else [])):
            lead = [(float(l), float(r)) for c, p, age, l, r in poses
                    if c.lower() == clip and abs(float(t) - float(p)) < .02 and .06 <= float(age) <= .14]
            if not lead or any((l-r if good.startswith('std_tknife') else r-l) < 12 for l, r in lead):
                raise ValueError(f'no rendered contact with healthy hand at {t}: {lead}')


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('control', type=Path)
    ap.add_argument('trial', type=Path)
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument('--render', action='store_true')
    mode.add_argument('--unchanged', action='store_true')
    ap.add_argument('--damage', choices=('left', 'right'))
    args = ap.parse_args()
    if args.damage and args.unchanged:
        ap.error('--damage requires an active arm injury')
    check(args.control.read_text(errors='replace'), args.trial.read_text(errors='replace'), args.render, args.unchanged, args.damage)
