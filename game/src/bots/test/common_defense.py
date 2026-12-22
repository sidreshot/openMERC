#!/usr/bin/python3
"""Integration: common_sentry.cfg, fixedtime 33333, quit at t83 instead of
 t49, replace the final preview exec with exec menus/om_survival_defense.cfg.
Only wave one is cleared by command. Check two ordinary waves, not --swarm.
"""
import re
import sys
from pathlib import Path


def check(path):
    text = path.read_text(errors='replace')
    assert 'ShutdownGame' in text and not re.search(r'overflowed|SnapPosition|^ERROR:', text, re.M)
    setup, start, wave = text.partition('Zombie Survive: wave 2 started, size 6')
    second, next_wave, third = wave.partition('Zombie Survive: wave 3 started, size 12')
    assert start and next_wave and 'Zombie Survive: wave 2 cleared' in second
    assert 'SHOP: sentry +1 -$400' in setup and 'SENTRY placed ' in setup
    assert 'SENTRY load ' in setup and 'SENTRY shot ' not in setup
    assert 'OMBULLET' not in text and 'SENTRY load ' not in wave
    assert re.findall(r'SHOP_CRATE .*? show (\d+)', second) == ['1', '0']
    ammo = 50
    gun = lock = last = None
    for number, phase in enumerate((second, third), 2):
        kills = set()
        initial = ammo
        locked = False
        for line in phase.splitlines():
            if line.startswith('SENTRY lock '):
                match = re.fullmatch(r'SENTRY lock (\d+) target (\d+)', line)
                assert match, line
                lock = match.groups()
                locked = True
            if not line.startswith('SENTRY shot '):
                continue
            match = re.fullmatch(r'SENTRY shot tick (\d+) ent (\d+) target (\d+) ammo (\d+) hp (\d+)->(-?\d+)', line)
            assert match, line
            tick, ent, target, left, before, after = match.groups()
            gun = gun or ent
            assert ent == gun and lock == (ent, target), line
            # The mount can lose sight and lock the same target again.
            # An uninterrupted sequence can skip one tick at its animation seam.
            if last is not None:
                gap = int(tick) - last
                assert gap > 0 and (locked or gap <= 2), line
            last, locked = int(tick), False
            ammo -= 1
            assert int(left) == ammo >= 0 and target not in kills, line
            assert int(before) > 0 and int(after) < int(before), line
            if int(after) <= 0:
                kills.add(target)
        print('wave', number, 'shots', initial-ammo, 'kills', len(kills), 'remaining', ammo)
        if number == 2:
            assert len(kills) == 6 and ammo > 0
        else:
            assert kills and ammo == 0


if __name__ == '__main__':
    check(Path(sys.argv[1]))
