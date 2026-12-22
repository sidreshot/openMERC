#!/usr/bin/python3
"""One survivor bullet in the common_floors.cfg scene, om_shotdebug 1,
om_botdebug 5, fixedtime 100000, common_alert_ticks, windup and hurt_alert on.
Use the crowd flags in DEVIATIONS.md. Before map, schedule via om_after:
  t10.8 "cmd omsetpos 168 -96 24 YAW PITCH", tSTART "+attack", tEND "-attack".
Phase          YAW PITCH START END
idle           211    7  11.6 11.9
alert          210    9  11.7 12.0
chase          184    9  12.2 12.5
attack         174   20  14.1 14.4
Check the actual bullet, not the input time. Keep heretic on the survivor.
"""
import argparse
import re
import sys
from decimal import Decimal
from pathlib import Path


def check(path, phase):
    text = Path(path).read_text(errors='replace')
    first = text.partition('\nomsetpos 320.0 -704.0')[0]
    if 'ShutdownGame' not in text or re.search('ERROR:|SnapPosition|ZOMBIE WINS', text):
        print(path, 'incomplete or invalid simulation')
        return False
    bullet = re.search(r'OMBULLET player .*? hp (\d+)->(\d+)', first)
    if not bullet or first.count('OMBULLET ') != 1 or not 0 < int(bullet[2]) < int(bullet[1]):
        print(path, 'expected a single nonlethal hit')
        return False
    stimulus = (r'CI_HURT ent (\d+) target 1 t ([\d.]+) from idle' if phase == 'idle'
                else r'CI_STATE ent (\d+) alert t ([\d.]+)')
    detected = re.search(stimulus, first)
    if not detected:
        print(path, 'missing initial detection')
        return False
    ent, start = detected.groups()
    calls = re.findall(r'CI_HEARD ent (\d+) caller (\d+) target 1 t ([\d.]+)', first)
    print(path, phase, 'hp', bullet.groups(), 'calls', sorted({(c, t) for _, c, t in calls}))
    # On a simultaneous wake-up the first bot to think may call for the victim.
    listeners = {e for e, _, _ in calls}
    if len(calls) != 3 or len(listeners) != 3:
        return False
    caller = calls[0][1]
    end = Decimal(start) + Decimal('0.30')
    if (caller in listeners or (caller != ent and (phase != 'idle' or ent not in listeners)) or
            any(c != caller or Decimal(t) != end for _, c, t in calls)):
        return False
    hit = re.search(rf'CI_HURT ent {ent} target 1 t ([\d.]+) from (\w+)', first)
    if not hit or hit[2] != phase or hit.start() > bullet.start():
        print('wrong hit phase or victim')
        return False
    when = Decimal(hit[1])
    if phase in ('chase', 'attack'):
        recovery = re.search(rf'CI_STATE ent {ent} (?:attack|chase) t ([\d.]+)', first[hit.end():])
        if not recovery or Decimal(recovery[1]) - when != Decimal('0.20'):
            print('wrong stagger recovery', when, recovery)
            return False
    after = first[bullet.end():]
    frames = re.findall(rf'CI_FRAME ent {ent} state (\w+) t ([\d.]+) dist (-?[\d.]+) speed ([\d.]+) fwd (-?\d+) target (\d+)', after)
    print('after hit', frames[:2])
    if not frames or (phase == 'idle' and Decimal(frames[0][1]) >= end):
        return False
    for state, t, _, _, fwd, target in frames:
        if target != '1' or state == 'idle':
            return False
        if Decimal(t) < end:
            if state != 'alert' or int(fwd):
                return False
        elif state == 'alert':
            return False
    if phase == 'chase' and not any(state == 'stagger' and float(speed) > 0 and int(fwd) > 0
                                    for state, _, _, speed, fwd, _ in frames):
        return False
    swing = re.search(rf'CI_HIT ent {ent} target 1 t ([\d.]+)', after)
    return bool(swing and 0 < Decimal(swing[1]) - when <= Decimal('1.00'))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('phase', choices=['idle', 'alert', 'chase', 'attack'])
    parser.add_argument('logs', nargs='+')
    args = parser.parse_args()
    sys.exit(not all([check(path, args.phase) for path in args.logs]))
