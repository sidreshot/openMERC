#!/usr/bin/python3
"""dm/nycctf1, fresh defense with pursuit, om_botdebug 8, vid_maxfps 60.
Enable common_shove and common_shove_grip; leave common_hurt_alert off.
om_after t22 "cmd omsetpos 0 2176 152 238 20"
om_after t27.0 "cmd omshove"
om_after t27.1 "+moveleft"
om_after t27.6 "-moveleft"
om_after t34 quit
Compare om_survival_common_shove_focus 0 and 1, not two different steps.
"""
import math
import re
import sys
from pathlib import Path


def check(control, trial):
    for text in (control, trial):
        if 'ShutdownGame' not in text or re.search('ERROR:|godmode ON|SnapPosition', text):
            raise ValueError('invalid run')
    shove = r'^CI_SHOVE ent (\d+) by 1 t (\S+) interrupt 1 '
    events = re.findall(shove, control, re.M)
    if len(events) != 1 or re.findall(shove, trial, re.M) != events:
        raise ValueError('need matching interrupted swings')
    actor, time = events[0]
    cry = rf'^OMsnd: .* start infected/pack/cry\d+\.wav ent {actor} '
    cries = [len(re.findall(cry, text, re.M)) for text in (control, trial)]
    if any(cries) and cries != [2, 1]:
        raise ValueError(f'unexpected alert sound counts: {cries}')
    start = round(float(time) * 10)
    release = (start + 5) / 10
    if f'CI_NOISE ent {actor} kind 2 target 1 t {release:.2f} ' not in control:
        raise ValueError('control did not reproduce footstep on release')
    if f'CI_STATE ent {actor} chase t {release + 0.3:.2f}\n' not in control:
        raise ValueError('control did not repeat the alert pause')
    for text in (control, trial):
        if f'CI_STEP ent 1 t {release:.2f} cycle 1 ' not in text:
            raise ValueError('no running step on release')
        prior = text.split('CI_SHOVE ent ')[0]
        first = re.search(rf'^CI_STATE ent {actor} alert t (\S+)', prior, re.M)
        if not first:
            raise ValueError('missing first alert')
        call = f'{float(first[1]) + 0.3:.2f}'
        if f'CI_STATE ent {actor} chase t {call}\n' not in prior or len(set(re.findall(
                rf'^CI_HEARD ent (\d+) caller {actor} target 1 t {re.escape(call)} ', prior, re.M))) != 2:
            return False
    after = trial.split('CI_SHOVE ent ')[1]
    chase = re.search(rf'^CI_STATE ent {actor} chase t (\S+)', after, re.M)
    # A sidestep can dodge the first swing. Check the attempt independently
    # from contact, and only allow the extra recovery after an actual miss.
    wind = re.search(rf'^CI_WIND ent {actor} target 1 t (\S+)', after, re.M)
    if not wind or not release <= float(wind[1]) <= release + 0.9:
        return False
    contact = round(float(wind[1]) * 10) + 1
    missed = f'CI_MISS ent {actor} target 1 t {contact / 10:.2f} ' in after
    hit = re.search(rf'^CI_HIT ent {actor} target 1 t (\S+) damage (\d+)', after, re.M)
    pos = {round(float(t)*10): tuple(map(int, xyz.split())) for t, xyz in re.findall(
        rf'^CI_POS ent {actor} t (\S+) at \(([^)]+)\)', trial, re.M)}
    moved = math.dist(pos[start+5], pos[start+6])
    print('shove', time, 'step', release, 'chase', chase and chase[1],
          'first stride', round(moved, 1), 'wind', wind[1], 'miss', missed, 'hit', hit and hit.groups())
    return (chase and float(chase[1]) == release and 10 < moved <= 27 and hit and
            round(float(hit[1]) * 10) == contact + (8 if missed else 0) and hit[2] == '21' and
            not re.search(rf'^CI_(?:NOISE|HOLD) ent {actor} |^CI_HEARD ent \d+ caller {actor} ', after, re.M))


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit('common_shove_hearing.py CONTROL TRIAL')
    sys.exit(not check(*(Path(p).read_text(errors='replace') for p in sys.argv[1:])))
