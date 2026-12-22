#!/usr/bin/python3
"""nycctf1 first-wave side view at 175 60 28 facing -X, om_botdebug 6.
One runner per gait, survivor at 114 584 69, feral 1, bent_cadence 1, pace 1.
Render from t10.9 through t15.5 and keep the game running for melee.
Do not sort by time: that hides rewinds.
"""
import argparse
import math
from pathlib import Path
import re


def check(path):
    text = path.read_text(errors='replace')
    ok = all(token in text for token in ('CI_WIND ', 'CI_HIT ', 'ShutdownGame'))
    tracks = {1: [], 2: [], 3: []}
    poses = re.findall(r'CI_FERAL gait (\d+) phase (\S+) .*\n(?:CI_ARM .*\n){2}'
                       r'CI_CONTACT gait \1 t (\S+) y (\S+) left', text)
    ok &= len(poses) == text.count('CI_CONTACT ')
    for gait, phase, t, y in poses:
        sample = float(t), float(y), float(phase)
        track = tracks[int(gait)]
        if not track or track[-1] != sample:
            track.append(sample)
    print(path.parent.name, 'melee and shutdown', ok)
    for gait, track in tracks.items():
        rewinds = jumps = matched = moving = phase_errors = 0
        period = 0.300 if gait == 3 else 0.375
        for (t0, y0, p0), (t1, y1, p1) in zip(track, track[1:]):
            dt, dy = t1 - t0, y1 - y0
            rewinds += dt < 0
            if -210 < y0 < y1 < 250 and dy > 2:
                moving += 1
                jumps += not 0 < dt <= 0.12
                matched += 180 * dt <= dy <= 285 * dt
                # Wrapped loop phase is logged to three decimal places.
                phase_errors += abs((p1 - p0 - dt / period + 0.5) % 1 - 0.5) > 0.002
        print(' gait', gait, 'samples', len(track), 'rewinds', rewinds,
              'bad intervals', jumps, 'phase errors', phase_errors, 'matched', matched, '/', moving)
        ok &= (all(math.isfinite(v) for pair in track for v in pair) and
               len(track) >= 10 and not rewinds and not jumps and not phase_errors and
               moving >= 8 and matched >= 0.9 * moving)
    return ok


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', nargs='+', type=Path)
    raise SystemExit(not all([check(p) for p in parser.parse_args().logs]))
