#!/usr/bin/python3
"""nycctf1 doorway, same survivor, pace and timing as common_overrun.py.
Enable wall_shoulder, fan, jamb and jamb_drive, continue through server t27.
For --move, cmd omsetpos 114 160 25 90 0 at t21, after both are in melee.
Use --contact for om_survival_common_contact 1 (later first impact).
"""
import argparse
from pathlib import Path
import re


def check(path, move, contact=False):
    text = path.read_text(errors='replace')
    ok = 'ShutdownGame' in text and 'godmode ON' in text and 'SnapPosition' not in text
    first, marker, after = text.partition('omsetpos 114.0 160.0')
    ok &= bool(marker) == move
    if move:
        # The client prints omsetpos after the server has taken its first
        # pursuit step. Stop measuring retreat at the server's new goal.
        redirect = re.search(r'CI_NAV ent 63 t (\S+) .*goal \(114 160 ', text)
        if not redirect:
            print(path.parent.name, 'missing pursuit route')
            return False
        first, after = text[:redirect.start()], text[redirect.start():]
    match = re.search(r'CI_SHOULDER ent 64 t (\S+) .*split 1 follower 63', first)
    if not match:
        print(path.parent.name, 'no opening for runner 63')
        return False
    opening = float(match[1])
    steps = [(float(t), float(y)) for t, y in re.findall(
        r'CI_STRIDE ent 63 t (\S+) speed \d+ y (\S+)', first) if float(t) >= opening]
    back = max((a-b for (_, a), (_, b) in zip(steps, steps[1:])), default=0)
    print(path.parent.name, 'opening', opening, 'largest retreat', round(back, 2))
    ok &= len(steps) >= 10 and back <= 1 and max(y for _, y in steps) >= 540
    for ent in (63, 64):
        hits = [round(float(t)*10) for t in re.findall(rf'CI_HIT ent {ent} target 1 t (\S+)', first)]
        winds = {round(float(t)*10) for t in re.findall(rf'CI_WIND ent {ent} target 1 t (\S+)', first)}
        print(ent, 'hits (ticks)', hits)
        if contact:
            ok &= bool(hits) and hits[0] == (187 if ent == 64 else 197)
        else:
            ok &= bool(hits) and hits[0] <= (185 if ent == 64 else 203)
        ok &= all(t-1 in winds for t in hits)
        ok &= all(8 <= b-a <= 9 for a, b in zip(hits, hits[1:]))
        if move:
            ok &= len(hits) >= 2
            ok &= bool(re.search(rf'CI_FRAME ent {ent} state chase .* target 1', after))
            ok &= bool(re.search(rf'CI_HIT ent {ent} target 1 ', after))
        else:
            ok &= bool(hits) and hits[-1] >= 270
    return ok


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--move', action='store_true')
    parser.add_argument('--contact', action='store_true')
    parser.add_argument('logs', nargs='+', type=Path)
    args = parser.parse_args()
    raise SystemExit(not all([check(p, args.move, args.contact) for p in args.logs]))
