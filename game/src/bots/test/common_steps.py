#!/usr/bin/python3
"""common_floors.cfg: omit floor moves, quit t18. Enable common_step_hearing,
common_plant, common_alert_ticks, common_shamble, om_botdebug 5. At t8.9
cmd omsetpos 64 -50 24 270 0, t9.3 +forward, t9.7 -forward. At fixedtime
16667 also try y=-64 (outside), -68 (inside). For 'second' stop at t9.8
instead. For 'resume' use om_survival_test_player_spot "64 -50 24 270",
the same t8.9 placement, +forward t8.9/t9.7 and -forward t9.3/t10.1
so the second start precedes the listener turning to see the player.
Stress the landing separately with the last -forward at t10.2/10.3/10.4:
the fourth pursuer can land on the group and fail the melee check.
Check measured steps; input timing alone cannot prove which one was heard.
"""
import argparse
import re
from decimal import Decimal
from pathlib import Path


def check(path, mode):
    text = path.read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search(r'ERROR:|SnapPosition|ZOMBIE WINS|overflow', text):
        raise ValueError('invalid run')
    steps = re.findall(r'CI_STEP ent 1 t (\S+) cycle (\d+) speed (\S+) at \((\S+) (\S+) ', text)
    heard = re.findall(r'CI_NOISE ent (\d+) kind 2 target 1 t (\S+) dist (\S+)', text)
    print(path.parent.name, 'steps', steps, 'heard', heard)
    if len(steps) < 2 or steps[0][1] != '1' or float(steps[0][2]) < 225 or steps[-1][1] != '0':
        raise ValueError('missing stride or stop')
    if not re.search(r'CI_POS ent 63 t 10.90 at \(64 -543 24\)', text) or any(
            abs(float(step[3]) - 64.125) > 0.01 for step in steps[:2]):
        raise ValueError('wrong initial listener position')
    # The stationary listener stands at y=-543.875 until after the first stride.
    if (-543.875 + 400 >= float(steps[0][4])) != (mode == 'inside'):
        raise ValueError('initial step on wrong side of hearing boundary')
    if mode in ('stop', 'resume'):
        if steps[1][1] != '0' or float(steps[1][2]) or float(steps[1][4]) >= -143.875:
            raise ValueError('expected a standstill inside the radius')
    if any(t == ts for _, t, _ in heard for ts, cycle, *_ in steps if cycle == '0'):
        raise ValueError('heard the bob reset as a footstep')
    if mode == 'stop':
        # CI_FRAME is sampled every third tick. The first sample after the
        # reset already includes the independent sight alert at 11.50.
        alerts = re.findall(r'CI_STATE ent (\d+) alert t (\S+)', text)
        if (heard or len(steps) != 2 or not alerts or alerts[0][0] != '63' or
                Decimal(alerts[0][1]) <= Decimal(steps[1][0]) or
                not re.search(r'CI_FRAME ent 63 state idle t 11\.20 .* target 0', text)):
            raise ValueError('expected silence until subsequent sighting')
        return
    index = {'inside': 0, 'second': 1, 'resume': 2}[mode]
    if len(steps) <= index or steps[index][1] != ('2' if mode == 'second' else '1'):
        raise ValueError('missing audible stride')
    when = steps[index][0]
    if not heard or not any(e == '63' and t == when for e, t, _ in heard) or any(float(d) > 400 for _, _, d in heard):
        raise ValueError('wrong step detection')
    calls = re.findall(r'CI_HEARD ent (\d+) caller (\d+) target 1 t (\S+)', text)
    if len(calls) != 3 or len({c for _, c, _ in calls}) != 1 or any(
            Decimal(t) - Decimal(when) != Decimal('0.30') for _, _, t in calls):
        raise ValueError('missing or mistimed call')
    pack = {calls[0][1]} | {e for e, _, _ in calls}
    if mode == 'resume':
        # The high spawn drops onto the group near t13. Sample through
        # contact, not just the last frame or a single successful swing.
        track = [(Decimal(t), int(z)) for t, z in re.findall(
            r'CI_POS ent 64 t (\S+) at \(-?\d+ -?\d+ (-?\d+)\)', text)]
        late = [z for t, z in track if 15 <= t <= 18]
        if len(late) < 9 or any(abs(z - 24) > 18 for z in late):
            raise ValueError(f'fourth pursuer not on floor at 15-18s: {late}')
    attackers = set(re.findall(r'CI_HIT ent (\d+) target 1 ', text))
    if len(pack) != 4 or attackers != pack:
        raise ValueError(f'after call: pack {sorted(pack)}, melee attackers {sorted(attackers)}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=['stop', 'inside', 'second', 'resume'])
    parser.add_argument('logs', type=Path, nargs='+')
    args = parser.parse_args()
    failed = False
    for log in args.logs:
        try:
            check(log, args.mode)
        except ValueError as error:
            print('FAIL', error)
            failed = True
    raise SystemExit(int(failed))
