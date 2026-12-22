#!/usr/bin/python3
"""First swing vs next cycle: common_run_clock doorway, fixedtime 100000,
render t12.1 through t21.7, om_fxview "114 -160 32 4 209 0 0", motion and
common_gaze 1. Compare launch off/on. Keep ghl_blend at its default 0.18.
Run common_arm_cycle.py on a separate, dense side capture as well.
"""
import argparse
from pathlib import Path
import re


def swings(text):
    # The late runner has a 300 ms cycle. Discard duplicate shadow passes,
    # not repeated phases: the first two frames must include the real fade.
    rows = re.findall(r'CI_ARM gait 3 side 0 phase (\S+) .* reach (\S+)\n'
                      r'CI_ARM gait 3 side 1 phase \1 .* reach (\S+)\n'
                      r'CI_CONTACT gait 3 t (\S+)', text)
    track = {}
    for phase, left, right, time in rows:
        pair = (phase, float(left), float(right))
        assert track.setdefault(float(time), pair) == pair
    times = list(track)
    assert len(times) >= 6 and 'ShutdownGame' in text
    clock = re.search(r'CI_RUNCLOCK gait 3 raw \S+ pose (\S+) blend (\S+)', text)
    assert clock and float(clock[1]) == times[0] == float(clock[2])
    errors = []
    for t, u in zip(times[:3], times[3:6]):
        phase, x, y = track[t]
        next_phase, a, b = track[u]
        assert phase == next_phase and abs(u - t - .300) < .001
        errors.extend((abs(x - a), abs(y - b)))
        print(t, phase, 'wrists', x, y, 'next', a, b)
    return max(errors)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('control', type=Path)
    parser.add_argument('test', type=Path)
    args = parser.parse_args()
    old, new = (p.read_text(errors='replace') for p in (args.control, args.test))
    # Server tracks for the entire pack, rendered heels for the late runner.
    # The other runners can still be fading from a different raw draw time.
    for key in ('POS', 'STATE', 'HEARD', 'HOLD', 'WIND', 'HIT', 'STRIDE', 'CONTACT gait 3'):
        a, b = (re.findall('^CI_' + key + ' .*', text, re.M) for text in (old, new))
        assert a and a == b, key + ' missing or changed'
    before, after = swings(old), swings(new)
    print('maximum wrist difference', round(before, 3), '->', round(after, 3))
    assert before > 1 and after <= .25, 'missing repro or unstable sprint entry'
