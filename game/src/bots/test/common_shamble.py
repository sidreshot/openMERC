#!/usr/bin/python3
"""Check common_floors.cfg with common_shamble and common_alert_ticks on.
Keep the t20 move. Run common_alert.py and common_floors.py on the same log.
CI_FRAME fwd is the planner's request, not the command after avoidance.
"""
import math
import re
import sys
from pathlib import Path


def check(path):
    text = Path(path).read_text(errors='replace')
    first, moved, _ = text.partition('\nomsetpos 320.0 -704.0')
    if not moved or 'ShutdownGame' not in text or re.search('ERROR:|SnapPosition|ZOMBIE WINS', text):
        print(path, 'incomplete run')
        return False
    call = re.search(r'CI_HEARD ent \d+ caller \d+ target 1 t ([\d.]+)', first)
    if not call:
        print(path, 'no call')
        return False
    positions = {(e, t): (int(x), int(y)) for e, t, x, y in re.findall(
        r'CI_POS ent (\d+) t ([\d.]+) at \((-?\d+) (-?\d+) ', first)}
    stopped, walking, sprinting = set(), set(), set()
    last = {}
    for e, state, t, speed, target in re.findall(
            r'CI_FRAME ent (\d+) state (\w+) t ([\d.]+) dist \S+ speed (\S+) fwd -?\d+ target (\d+)', first):
        xy = positions.get((e, t))
        v = float(speed)
        if not xy or not math.isfinite(v):
            return False
        if state == 'idle':
            if target != '0' or v > 150 or float(t) >= float(call[1]):
                print(path, 'invalid idle', e, t, v, target)
                return False
            if v == 0:
                stopped.add(e)
            if e in last:
                then, prev = last[e]
                step = math.dist(prev, xy)
                # Integer positions can add up to sqrt(2) units of error.
                if step > 150 * (float(t) - then) + 1.5:
                    print(path, 'idle displacement', e, t, step)
                    return False
                if step > 20 and v > 80:
                    walking.add(e)
            last[e] = float(t), xy
        if state in ('chase', 'attack') and target == '1' and v >= 230 and 0 < float(t) - float(call[1]) <= 0.51:
            sprinting.add(e)
    print(path, 'paused', sorted(stopped), 'walked', sorted(walking), 'sprinted', sorted(sprinting))
    return len(stopped) == 4 and stopped == walking == sprinting


if __name__ == '__main__':
    sys.exit(len(sys.argv) < 2 or not all([check(p) for p in sys.argv[1:]]))
