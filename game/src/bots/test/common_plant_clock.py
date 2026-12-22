#!/usr/bin/python3
"""Repeat the common_launch.py doorway with the same fixedtime 100000.
Compare independent starts (not across cvar values). The brief release of
gait 2 used to carry a different pre-pause pose into its first stride.
"""
import argparse
import math
from pathlib import Path
import re


def sample(path):
    text = path.read_text(errors='replace')
    assert 'ShutdownGame' in text and 'CI_HIT ' in text
    assert 'CI_STATE ent 63 alert t 14.40' in text
    assert 'CI_HOLD ent 63 t 14.50' in text
    server = re.findall(r'^CI_(?:POS|STATE|HEARD|HOLD|STRIDE|WIND|HIT) .*', text, re.M)
    clock = re.search(r'CI_RUNCLOCK gait 2 raw (\S+) pose (\S+) blend (\S+) last \S+ play (\S+)', text)
    assert clock, 'missing sprint clock'
    raw, pose, blend, play = map(float, clock.groups())
    assert pose == blend == play == 14.7 and math.isfinite(raw)
    contacts = {}
    for row in re.findall(r'CI_CONTACT gait 2 t (\S+) y (\S+) left (\S+) (\S+) right (\S+) (\S+)', text):
        t, *coords = map(float, row)
        if t > pose + .31:
            break
        assert all(map(math.isfinite, coords))
        assert contacts.setdefault(t, coords) == coords, 'colour/shadow mismatch'
    assert list(contacts) == [14.7, 14.8, 14.9, 15.0]
    return server, raw, contacts


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', type=Path, nargs='+')
    samples = [sample(path) for path in parser.parse_args().logs]
    assert len(samples) >= 3 and all(s == samples[0][0] for s, _, _ in samples), 'need three matching chases'
    clocks = [raw for _, raw, _ in samples]
    assert max(clocks) - min(clocks) >= .0001, 'need distinct draw clocks'
    print('first draw times', clocks)
    for t in samples[0][2]:
        spread = max(max(c) - min(c) for c in zip(*(track[t][1:] for _, _, track in samples)))
        print(t, 'max heel spread', round(spread, 4))
        assert spread <= .001, 'draw time leaked into planted feet'
