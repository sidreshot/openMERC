#!/usr/bin/python3
"""common_wound_voice.py scene, g3_debug 1, om_survival_common_leg_wound 1.
Use yaw 166, pitch 19 (body), 23 (thigh) or 31 (shin), fire t14.1 to
14.4 only. Check the actual entry wound and movement after the rally;
CI_FRAME fwd alone is the intent *before* the limp cap in Finalize.
For --move, add om_after t15 "cmd omsetpos 320 -704 164 180 0" and
quit at t50. Check the chase, recovery and a real swing upstairs.
"""
import argparse
import re
from pathlib import Path


def check(path, part, move):
    text = path.read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search(r'ERROR:|SnapPosition|ZOMBIE WINS', text):
        raise ValueError('incomplete scene')
    zone, hp, fwd = {'body': ('14', '55', '2000'), 'thigh': ('16', '78', '900'),
                     'shin': ('20', '78', '900')}[part]
    if (re.findall(r'G3 zones (\d+) exit', text) != [zone] or text.count('OMBULLET ') != 1 or
            not re.search(rf'OMBULLET player .* hp 100->{hp} mesh 1', text)):
        raise ValueError('wrong wound or damage')
    hurt = re.search(r'CI_HURT ent (\d+) target 1 t 15\.40 from idle', text)
    if not hurt:
        raise ValueError('missing victim')
    ent = hurt[1]
    if (not re.search(rf'CI_HEARD ent {ent} caller \d+ target 1 t 15\.50 ', text) or
            not re.search(rf'CI_HIT ent {ent} target 1 t 15\.60 ', text)):
        raise ValueError('missed rally or attack')
    frames = dict(re.findall(rf'CI_FRAME ent {ent} state (?:alert|attack) t (15\.[47]0) dist ([\d.]+) '
                             r'speed [\d.]+ fwd \d+ target 1', text))
    if (frames.get('15.40') != '80.5' or '15.70' not in frames or
            not re.search(rf'CI_FRAME ent {ent} state attack t 15\.70 .* fwd {fwd} target 1', text)):
        raise ValueError('wrong approach or lost target')
    distance = float(frames['15.70'])
    print(path.parent.name, part, 'zone', zone, 'hp', hp, 'distance', frames)
    if not (30 <= distance <= 40 if part == 'body' else 60 <= distance <= 72):
        raise ValueError('wrong speed after wound')
    if move:
        upstairs = text.partition('\nomsetpos 320.0 -704.0')[2]
        speeds = {t: float(v) for t, v in re.findall(
            rf'CI_FRAME ent {ent} state chase t (\S+) dist \S+ speed (\S+) fwd \S+ target 1', upstairs)}
        hits = re.findall(rf'CI_HIT ent {ent} target 1 t (\S+)', upstairs)
        if not hits or not re.search(rf'CI_POS ent {ent} t \S+ at \(-?\d+ -?\d+ 160\)', upstairs):
            raise ValueError('failed to reach survivor upstairs')
        print('chase', speeds.get('17.50'), 'after limp', speeds.get('21.70'), 'first hit', hits[0])
        if part == 'body':
            if speeds.get('17.50', 0) < 200:
                raise ValueError('body shot slowed pursuit')
        elif (not all(50 <= speeds.get(t, 0) <= 80 for t in ('17.50', '21.10')) or
              speeds.get('21.70', 0) < 200):
            raise ValueError('missing limp or recovery')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--move', action='store_true')
    parser.add_argument('part', choices=('body', 'thigh', 'shin'))
    parser.add_argument('logs', type=Path, nargs='+')
    args = parser.parse_args()
    failed = False
    for log in args.logs:
        try:
            check(log, args.part, args.move)
        except ValueError as error:
            print('FAIL', log, error)
            failed = True
    raise SystemExit(int(failed))
