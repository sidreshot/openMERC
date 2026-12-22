#!/usr/bin/python3
"""Check the nycctf1 yard exit, first wave, om_botdebug 6, fixedtime 100000.
Use the survival preview with common pace, motion, overrun and ground ring on;
cmd heretic at t10.7, cmd omsetpos 114 584 69 -95 8 at t10.8, quit after t20.
"""
from pathlib import Path
import re
import sys


def check(path):
    text = path.read_text(errors='replace')
    ok = 'ShutdownGame' in text and 'SnapPosition' not in text
    ok &= 'CI_HOLD ent 63 t 14.40' in text and 'CI_HOLD ent 63 t 14.50' in text
    for ent in (63, 64):
        samples = [(float(t), float(y)) for t, y in re.findall(
            rf'CI_STRIDE ent {ent} t (\S+) speed \d+ y (\S+)', text)
                   if 14.7 <= float(t) <= 15.4]
        steps = [b - a for (_, a), (_, b) in zip(samples, samples[1:])]
        near = [float(t) for t, x, y, z in re.findall(
            rf'CI_POS ent {ent} t (\S+) at \(([-\d]+) ([-\d]+) ([-\d]+)\)', text)
                if 14.7 < float(t) <= 19.5 and (int(x)-114)**2 + (int(y)-584)**2 <= 80**2
                and abs(int(z)-56) < 18]
        print(path.parent.name, ent, 'forward steps', [round(v, 2) for v in steps],
              'near player', near[:1])
        ok &= [t for t, _ in samples] == [i/10 for i in range(147, 155)]
        # Both need forward progress: the second runner used to turn sideways
        # across the exit for one tick without actually losing ground on Y.
        ok &= bool(near) and bool(steps) and min(steps) > 10
    hits = re.findall(r'CI_HIT ent 6[34] target 1 t (\S+)', text)
    print('first hit', hits[:1])
    return ok and bool(hits) and float(hits[0]) <= 18.5


if __name__ == '__main__':
    results = [check(Path(arg)) for arg in sys.argv[1:]]
    sys.exit(not results or not all(results))
