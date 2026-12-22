#!/usr/bin/python3
"""common_leg.py scene with mobile, hurt_alert, leg_wound, stagger_stride on.
Shoot from t14.1 through t14.6, then at t14.6 move the survivor with
cmd omsetpos 320 -704 164 180 0. Quit at t22. Use yaw 166 pitch 23 for
an already limping attacker, or yaw 166 pitch 19 and --fit for one
without a leg wound. For --crowd, shoot one tick later (server times
15.50/15.90, yaw 166 pitch 19, mesh fallback), move right after the
second hit and check the exit past another runner. The original exit
distance at 16.60 was 572.9 units with stagger_stride off. Use om_botdebug
5 and keep logging through 16.90 to check all four runners at the door.
Use common_stagger.cfg for this scene. --control verifies the original
stop and exit with stagger_stride off; it is not a passing --crowd run.
"""
import argparse
import re
from pathlib import Path


def check_exit(after, wounded):
    # On nycctf1 the jamb starts at y=-100. The last runner in the
    # reference column is at -152 by 16.60. Require one clear hull exit.
    tracks = {}
    for ent, tick, y in re.findall(r'CI_POS ent (\d+) t (16\.[0369]0) at \(-?\d+ (-?\d+) ', after):
        tracks.setdefault(ent, []).append((tick, int(y)))
    times = ['16.00', '16.30', '16.60', '16.90']
    if len(tracks) != 4 or wounded not in tracks:
        raise ValueError(f'expected four runners including {wounded}: {list(tracks)}')
    print('door y', {ent: [y for _, y in rows] for ent, rows in tracks.items()})
    for ent, rows in tracks.items():
        chase = re.findall(rf'CI_FRAME ent {ent} state chase t (16\.[369]0) .* target 1\b', after)
        if [t for t, _ in rows] != times or chase != times[1:]:
            raise ValueError(f'runner {ent}: missing position or interrupted chase')
        ys = [y for _, y in rows]
        if ys[2] > -128 or any(b >= a for a, b in zip(ys, ys[1:])):
            raise ValueError(f'runner {ent}: delayed or reversed at doorway: {ys}')


def check(path, fit, crowd, control=False):
    text = path.read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search(r'ERROR:|SnapPosition|ZOMBIE WINS', text):
        raise ValueError('incomplete scene')
    before, moved, after = text.partition('\nomsetpos 320.0 -704.0')
    wounds = re.findall(r'CI_HURT ent (\d+) target 1 t (\S+) from (\w+)', before)
    if not moved or len(wounds) != 2:
        raise ValueError('expected two hits before survivor moved')
    ent = wounds[0][0]
    first, second, chase = ('15.50', '15.90', '16.10') if crowd else ('15.40', '15.80', '16.00')
    if wounds != [(ent, first, 'idle'), (ent, second, 'attack')]:
        raise ValueError(f'unexpected hits: {wounds}')
    zones = re.findall(r'G3 zones (\d+) exit', before)
    hp = re.findall(r'OMBULLET player .* hp (\d+)->(\d+) mesh (\d)', before)
    if crowd:
        if hp != [('100', '55', '0'), ('55', '10', '0')]:
            raise ValueError(f'unexpected crowd hits: {hp}')
    elif (len(hp) != 2 or not zones or hp[1][2] != '1' or not 0 < int(hp[1][1]) < int(hp[1][0]) or
            (not fit and zones != ['16', '13']) or (fit and any(int(z) >= 16 for z in zones))):
        raise ValueError(f'unexpected damage: {zones} {hp}')
    if (not re.search(rf'CI_HIT ent {ent} target 1 t 15\.60 ', before) or
            f'CI_STATE ent {ent} chase t {chase}\n' not in after or 'CI_HIT ' in after):
        raise ValueError('wrong swing, recovery time or out-of-range hit')
    frames = re.findall(rf'CI_FRAME ent {ent} state (\w+) t (\S+) dist (\S+) speed (\S+) fwd (\S+) target (\d+)', after)
    if (len(frames) < 3 or frames[0][1] != '16.00' or float(frames[0][2]) < 600 or
            any(row[5] != '1' for row in frames) or frames[0][4] != ('2000' if fit else '900')):
        raise ValueError('lost target, wrong leg state or missed recovery sample')
    print(path.parent.name, 'zones', zones, 'recovery', frames[:2])
    if crowd:
        print('exit distance at', frames[2][1], frames[2][2])
        check_exit(after, ent)
    if control:
        if float(frames[0][3]) != 0 or frames[2][2] != '572.9':
            raise ValueError('control did not reproduce the original stop and exit')
    elif float(frames[0][3]) < (150 if fit else 45) or float(frames[1][2]) >= float(frames[0][2]):
        raise ValueError('stopped during swing recovery')
    if crowd and (frames[0][0] != 'stagger' or frames[1][:2] != ('chase', '16.30') or
                  float(frames[1][3]) < 80 or frames[2][1] != '16.60' or float(frames[2][2]) > 573):
        raise ValueError('pinned behind another runner or slower than original exit')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--fit', action='store_true')
    door = parser.add_mutually_exclusive_group()
    door.add_argument('--crowd', action='store_true')
    door.add_argument('--control', action='store_true')
    parser.add_argument('logs', type=Path, nargs='+')
    args = parser.parse_args()
    failed = False
    for log in args.logs:
        try:
            crowd = args.crowd or args.control
            check(log, args.fit or crowd, crowd, args.control)
        except ValueError as error:
            print('FAIL', log, error)
            failed = True
    raise SystemExit(int(failed))
