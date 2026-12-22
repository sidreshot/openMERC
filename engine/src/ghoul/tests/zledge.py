#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare sudctf1 deck and ladder logs (om_botdebug 7, zmotion, zledge,
zcrest, zgrip, run_clock). Use common_mantle.py's two player positions for
DECK; for LADDER use 240 -97 -195 then 608 -15 -103, facing west. Capture
through t41, cap 10 for the deck. Include both the approach and the exit.
Optionally repeat the deck with the same camera and zclimb_clock enabled.
For --handoff use zclimb_clock and zrelease, cap 999 and a small viewport
to sample the first 35 ms after the change to the jump clip.
"""
from collections import defaultdict
from pathlib import Path
import sys


def check(path, ladder):
    text = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in text and '"om_survival_common_zledge" is "1"' in text
    assert 'CI_CREST ' in text and 'CI_ZM ' in text
    if ladder:
        assert 'CI_LADDER ' in text and 'CI_ZGRIP ' in text and 'CI_MANTLE ' not in text
        assert 'CI_ZLEDGE ' not in text and 'CI_ZPULL ' not in text, 'false deck on ladder'
        return
    climbs, pulls, releases = set(), set(), set()
    hands = defaultdict(dict)
    for line in text.splitlines():
        if line.startswith('CI_ZM '):
            _, actor, _, clip, t, *_ = line.split()
            if clip == 'climb':
                climbs.add((actor, t))
        elif line.startswith('CI_ZPULL '):
            _, actor, t, shift = line.split()
            assert float(shift) == 0, line
            pulls.add((actor, t))
        elif line.startswith('CI_ZLEDGE '):
            _, actor, t, side, _, top, gap, height, *_ = line.split()
            if -8.5 <= float(top) <= 14.5:
                assert abs(float(gap) - 1) < .3 and abs(float(height) - 3) < .3, line
                hands[actor, side][float(t)] = float(top)
            if float(top) < -24 and float(height) > 15:
                releases.add((actor, side))
    assert pulls and pulls <= climbs and 'CI_MANTLE ' in text
    held = {a for (a, side), samples in hands.items() if (a, side) in releases and
            samples[min(samples)] - samples[max(samples)] > 15}
    assert len(held) >= 3, held
    print(path, 'held through rise and released:', sorted(held))


def flank(path):
    """12 Common, sudctf1 ladder lane, cap 10, render through t41.5.

    View 202 -111 -168 -13 26. Move at 24.5 and 33.5 as for LADDER.
    The last approach catches a deck beside the right hand at t41.4.
    """
    lines = Path(path).read_text(errors='replace').splitlines()
    assert any('ShutdownGame' in line for line in lines)
    assert any(line.startswith('CI_LADDER ent 62 t 41.40 ') for line in lines)
    assert any(line.startswith('CI_ZM 62 3 climb 41.4000 ') for line in lines)
    assert not any(line.startswith(('CI_ZLEDGE ', 'CI_ZPULL ', 'CI_MANTLE ')) for line in lines), 'false deck on ladder'
    hands = {(v[2], v[3]) for v in map(str.split, lines) if v[:2] == ['CI_ZGRIP', '62']}
    assert all((t, side) in hands for t in ('41.3000', '41.4000') for side in '01')
    print(path, 'ladder flank: both hands stayed on ladder track')


def handoff(path):
    text = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in text and 'CI_MANTLE ' in text
    grips, exits, held = defaultdict(dict), defaultdict(dict), defaultdict(set)
    ticks = {}
    for line in text.splitlines():
        if line.startswith('CI_CREST '):
            _, actor, t, tick, *_ = line.split()
            ticks[actor, float(t)] = float(tick)
        elif line.startswith('CI_ZLEDGE '):
            _, actor, t, side, _, top, gap, height, *_ = line.split()
            if -8.5 <= float(top) <= 14.5:
                assert abs(float(gap) - 1) < .3 and abs(float(height) - 3) < .3, line
                held[actor, side].add(float(t))
        elif line.startswith(('CI_GRIP ', 'CI_ZEXIT ')):
            tag, actor, side, t, root, _, _, z = line.split()
            track = (grips if tag == 'CI_GRIP' else exits)[actor, side]
            sample = float(root), float(z)
            assert track.setdefault(float(t), sample) == sample, ('draw pass', line)

    released, steps = set(), {}
    for key, track in exits.items():
        if not held[key]:
            continue
        actor, side = key
        first, last = min(held[key]), max(held[key])
        start, end = grips[key][first], grips[key][last]
        if end[0] - start[0] > 15:
            assert abs(end[1] - start[1]) < .4, (key, start, end)
            assert any(0 < t - last <= .3 and z > end[1] + 15 for t, (_, z) in track.items()), key
            released.add(key)
        # Include tick zero. Subtract body travel, not the world-space rise.
        before, after = max(grips[key]), min(track)
        if 0 < after - before <= .05 and ticks[actor, after] <= .35:
            root, z = grips[key][before]
            next_root, next_z = track[after]
            steps[key] = abs((next_z - next_root) - (z - root))
            assert steps[key] < 10, (key, before, after, steps[key])
    both = {a for a, _ in released if (a, '0') in released and (a, '1') in released}
    assert len(both) >= 3 and len(steps) >= 6, ('insufficient samples', both, steps)
    print(path, 'both hands held and released:', sorted(both), 'short transitions:', len(steps),
          'max relative dz:', round(max(steps.values()), 2))


def follow(path):
    # A long exit should not redisplay the stock jump's raised guard
    # between the downstroke and the first grounded stride.
    text = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in text
    ticks, wrists = {}, {}
    runs = defaultdict(list)
    for line in text.splitlines():
        if line.startswith('CI_CREST '):
            _, actor, t, tick, _, x, y, z, _, _, shift, _ = line.split()
            ticks[actor, t] = float(tick)
            if float(tick) >= 4:
                assert not any(map(float, (x, y, z, shift))), line
        elif line.startswith('CI_ZEXIT '):
            _, actor, side, t, root, _, _, z = line.split()
            if ticks[actor, t] >= 4:
                height = float(z) - float(root)
                assert height < 8, ('raised guard', line)
                assert wrists.setdefault((actor, side, float(t)), height) == height, line
        elif line.startswith('CI_ZM '):
            _, actor, _, clip, t, *_ = line.split()
            if clip == 'run':
                runs[actor].append(float(t))
    late = {a for (a, t), tick in ticks.items() if tick >= 5}
    assert late and wrists, 'no long exits'
    for actor in late:
        last = max(t for a, _, t in wrists if a == actor)
        assert all((actor, side, last) in wrists for side in ('0', '1'))
        assert any(0 < t - last <= .15 for t in runs[actor]), ('no return to run', actor, last)
    print(path, 'long exits:', sorted(late), 'wrist samples:', len(wrists),
          'highest relative z:', round(max(wrists.values()), 2))


def phases(path):
    samples = {}
    for line in Path(path).read_text(errors='replace').splitlines():
        if line.startswith('CI_ZM '):
            _, actor, _, clip, t, age, phase, *_ = line.split()
            if clip == 'climb':
                key = (actor, t, age)
                assert samples.setdefault(key, phase) == phase, ('draw pass', key)
    return samples


if __name__ == '__main__':
    if len(sys.argv) >= 3 and sys.argv[1] == '--flank':
        for path in sys.argv[2:]:
            flank(path)
        sys.exit(0)
    if len(sys.argv) >= 3 and sys.argv[1] in ('--handoff', '--follow'):
        test = handoff if sys.argv[1] == '--handoff' else follow
        for path in sys.argv[2:]:
            test(path)
        sys.exit(0)
    if len(sys.argv) not in (3, 4):
        sys.exit('usage: zledge.py DECK LADDER [REPEAT_DECK] | --flank LADDER ... | --handoff FAST_DECK ... | --follow LONG_EXIT ...')
    check(sys.argv[1], False)
    check(sys.argv[2], True)
    if len(sys.argv) == 4:
        check(sys.argv[3], False)
        a, b = phases(sys.argv[1]), phases(sys.argv[3])
        assert a.keys() == b.keys() and len(a) >= 9, 'unmatched deck poses'
        for key in sorted(a):
            assert a[key] == b[key], ('climb drift', key, a[key], b[key])
        print('repeatable climb phases:', len(a))
