#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check the two-clear Zombie Survive fixture with s_om_debug 1, om_botdebug 4.
Use wave_pause 3, clear waves at 15 and 23 s. --control: off or no assets.
"""
import argparse
import re
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('log', type=Path)
parser.add_argument('--control', action='store_true')
parser.add_argument('--waves', type=int, default=2)
args = parser.parse_args()
text = args.log.read_text(errors='replace')
assert 'ShutdownGame' in text and 'ran dry' not in text
assert 'ERROR: Server disconnected' not in text and 'SZ_GetSpace: overflow' not in text
assert text.count('music designer piece 0 (sound/music/DM1/') == 1
phase = 0
events = []
breaks = []
for line in text.splitlines():
    match = re.search(r'CI_WAVE_HUD t \S+ (\d+) (\d+) (\d+) [01]', line)
    if match:
        wave, left, seconds = map(int, match.groups())
        if seconds and not phase:
            breaks.append(wave)
        phase = wave if seconds and not left else 0
    match = re.search(r'OMsnd: \[p=(\d+)\] break wave (\d+) track (\d+)', line)
    if match:
        clock, wave, track = map(int, match.groups())
        assert wave == phase and track == ((wave - 1) % 4 + 1 if wave else 0), line
        events.append((wave, clock))
assert breaks == list(range(1, args.waves + 1)) and not phase, breaks
expected = [n for wave in breaks for n in (wave, 0)]
assert [w for w, _ in events] == ([] if args.control else expected), events
for start, end in zip(events[::2], events[1::2]):
    assert end[1] > start[1], events
print(args.log.parent.name, events)
