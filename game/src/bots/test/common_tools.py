#!/usr/bin/python3
"""Check common_engineer.cfg and common_medic.cfg. Optional listen + peer logs for ally treatment."""
from pathlib import Path
import re
import sys


def load(path):
    log = Path(path).read_text(errors='replace')
    assert 'Shutting down input' in log and not re.search('overflowed|SnapPosition|^ERROR:', log, re.M)
    return log


def check_repair(log):
    assert log.count('SHOP: sentry +1 -$300') == 6
    assert 'SHOP: sentry already owned or full ($500)' in log
    assert 'FIGHTER kits 6 -> 5' in log and 'SENTRY load 50' in log
    repair = re.findall(r'FIGHTER repair t (\S+) gun (\d+) hp (\d+) -> (\d+)', log)
    assert len(repair) >= 2 and len({r[1] for r in repair}) == 1, repair
    for i, (time, _, before, after) in enumerate(repair):
        assert int(after) == min(100, int(before) + 10)
        if i:
            assert before == repair[i-1][3] and abs(float(time) - float(repair[i-1][0]) - .5) < .01
    clips = re.findall(r'ominv: .*? clip (\d+)/18 reserve (\d+)', log)
    assert len(clips) == 4 and clips[1] == clips[2] and clips[2][0] == clips[3][0], clips
    assert int(clips[2][1]) - int(clips[3][1]) == 50
    print('engineer', repair, clips)


def check_medic(log, peer=None):
    wind = re.findall(r'FIGHTER wind t (\S+) target 1', log)
    shots = re.findall(r'FIGHTER inject t (\S+) slot (\d+) target 1 charge (\d+) hp (\d+) amount 20', log)
    assert len(wind) == len(shots) == 1, (wind, shots)
    time, slot, charge, hp = shots[0]
    assert abs(float(time) - float(wind[0]) - .4) < .01
    assert (slot, charge) == (('2', '50') if peer else ('1', '0'))
    assert 'NEED WOUNDED TARGET' in (peer or log)
    if not peer:
        assert 'RECHARGING' in log and log.count('INJECTOR 100 / 100') == 2
        assert set(re.findall(r'ominv: .*? clip (\d+)/18', log)) == {'18'}
    ticks = re.findall(r'FIGHTER heal t (\S+) target 1 hp (\d+)', log)
    assert len(ticks) == 20
    for i, (t, h) in enumerate(ticks, 1):
        assert int(h) == int(hp) + i and abs(float(t) - float(time) - .2 * i) < .01
    assert f'ominv: health {ticks[-1][1]} ' in log
    print('medic', shots[0], 'last tick', ticks[-1])


check_repair(load(sys.argv[1]))
check_medic(load(sys.argv[2]))
if len(sys.argv) > 3:
    check_medic(load(sys.argv[3]), load(sys.argv[4]))
