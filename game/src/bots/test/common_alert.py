#!/usr/bin/python3
"""Use common_floors.cfg with +set om_survival_common_alert_ticks 1.
Check the first sighting, the shriek and the other three bots before the
first floor change. Run common_floors.py separately for the actual route.
For --shot, add om_after t10.9 "+attack" and om_after t11.5 "-attack"
on separate lines in the test cfg before loading the map.
For --plant use om_botdebug 5 and om_survival_common_plant 1. Check
every grounded bot that entered alert, including those hearing a shot.
"""
import argparse
import re
import sys
from decimal import Decimal
from pathlib import Path


def check(path, shot, plant=False):
    text = Path(path).read_text(errors='replace')
    first, moved, _ = text.partition('\nomsetpos 320.0 -704.0')
    if not moved or 'ShutdownGame' not in text or re.search('ERROR:|SnapPosition|ZOMBIE WINS', text):
        print(path, 'invalid run')
        return False
    if shot:
        heard = dict(re.findall(r'CI_NOISE ent (\d+) kind 1 target 1 t ([\d.]+)', first))
        if len(heard) != 4 or len(set(heard.values())) != 1:
            print(path, 'expected one shot heard by four', heard)
            return False
        start = next(iter(heard.values()))
        chase = re.search(r'CI_STATE ent (\d+) chase t ([\d.]+)', first)
    else:
        alert = re.search(r'CI_STATE ent (\d+) alert t ([\d.]+)', first)
        if not alert:
            print(path, 'no sighting')
            return False
        start = alert[2]
        chase = re.search(rf'CI_STATE ent ({alert[1]}) chase t ([\d.]+)', first[alert.end():])
    if not chase:
        print(path, 'no chase')
        return False
    caller, end = chase.groups()
    pause = Decimal(end) - Decimal(start)
    print(path, 'caller', caller, start, '->', end, 'pause', pause)
    if pause != Decimal('0.30'):
        return False
    if plant:
        for ent in heard if shot else [caller]:
            samples = re.findall(rf'CI_HOLD ent {ent} t ([\d.]+) at \(([^)]+)\) speed (\S+)', first)
            # The caller changes its listeners to chase before they think on the last tick.
            ticks = 4 if ent == caller else 3
            print('hold', ent, samples)
            if ([Decimal(t) for t, _, _ in samples] != [Decimal(start) + Decimal(i) / 10 for i in range(ticks)] or
                    len({pos for _, pos, _ in samples}) != 1 or any(float(v) != 0 for _, _, v in samples)):
                return False
    listeners = set(re.findall(rf'CI_HEARD ent (\d+) caller {caller} target 1 t {re.escape(end)} ', first))
    if len(listeners) != 3 or caller in listeners:
        print('unexpected listeners', listeners)
        return False
    if shot and set(heard) != listeners | {caller}:
        return False
    for ent in listeners | {caller}:
        frames = re.findall(rf'CI_FRAME ent {ent} state (\w+) t ([\d.]+).*? fwd (-?\d+) target (\d+)', first)
        if not any(state == 'idle' and target == '0' and Decimal(t) < Decimal(start)
                   for state, t, _, target in frames):
            return False
        for state, t, fwd, target in frames:
            dt = Decimal(t) - Decimal(end)
            if state == 'alert' and ((not shot and ent != caller) or int(fwd) or dt >= 0):
                return False
            if dt > 0:
                if dt > Decimal('0.30') or state not in ('chase', 'attack') or target != '1':
                    print(ent, 'late or wrong target', state, t, target)
                    return False
                break
        else:
            return False
    print('same prey, no second alert:', sorted(listeners))
    return True


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--shot', action='store_true')
    parser.add_argument('--plant', action='store_true')
    parser.add_argument('logs', nargs='+')
    args = parser.parse_args()
    sys.exit(not all([check(p, args.shot, args.plant) for p in args.logs]))
