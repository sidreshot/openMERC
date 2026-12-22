#!/usr/bin/python3
"""Seven scripted clears, stable card draws, free choices and sapper overflow."""
from pathlib import Path
import re
import sys

for path in sys.argv[1:]:
    log = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in log and not re.search('overflowed|SnapPosition|^ERROR:', log, re.M)
    supplies = re.findall(r'FIGHTER supply slot 1 wave (\d+) grenades (\d+) LM (\d+) pouch (\d+) (\d+)', log)
    assert len(supplies) == 7, supplies
    for n, row in enumerate(supplies, 1):
        wave, grenades, lm, g, m = map(int, row)
        assert wave == n and grenades + g == 10*n and lm + m == 25*n, row
    offers = re.findall(r'FIGHTER offer slot 1 serial \d+ pick (\d+) ids (\d+ \d+ \d+)', log)
    picks = re.findall(r'FIGHTER pick slot 1 role 2 skills (\d+) money (\d+)', log)
    assert len(offers) == 7 and len(picks) == 4, (offers, picks)
    assert offers[0] == ('0', '1 2 3') and picks[0] == ('0', '300')
    for i in range(1, 4):
        offer = offers[2*i]
        assert offer == offers[2*i-1] and int(offer[0]) == i
        ids = set(map(int, offer[1].split()))
        mask, money = map(int, picks[i])
        prev = int(picks[i-1][0])
        assert len(ids) == 3 and all(1 <= k <= 5 and not prev & (1 << (k-1)) for k in ids)
        assert mask in {prev | (1 << (k-1)) for k in ids} and money == 300 + 200*i
    assert re.search(r'LM 99 \+ 76 STORED.*OMMINE \d+ plant at.*LM 99 \+ 75 STORED', log, re.S)
    print(Path(path).parent.name, picks, 'LM 99+76 -> plant -> 99+75')
