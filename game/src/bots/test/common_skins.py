#!/usr/bin/python3
"""Check six common skins on nycctf1 (common_stagger.cfg, no shots/move,
6 infected, om_botdebug 6, sprint 2, feral 1, run_clock 1, spawn_interval 1,
wave_pause 90; clear t19.5, quit t51.7. Enable refresh and set om_entdump 1
at t12.6..22.5 every 100 ms and t51.0 to check live and bodyque handles.
Pass paired default and om_survival_common_skins 1 listen-server stdout logs.
"""
import re
import sys
from pathlib import Path


def load(path):
    text = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in text and not re.search(
        r'ERROR:|SnapPosition|overflow|couldn.t play animation|OMZI.*not found', text, re.I), path
    return text


def check(control, enabled):
    a, b = load(control), load(enabled)
    assert 'CI_SKIN ' not in a
    skins = re.findall(r'CI_SKIN ent (\d+) model (omzi[1-6])\b', b)
    assert len(set(skins)) == len(set(dict(skins).values())) == 6, skins
    actors = set(dict(skins))
    for event in ('CI_POS', 'CI_FEET', 'CI_WIND', 'CI_HIT'):
        rows = re.findall('^' + event + ' .*', b, re.M)
        assert rows and rows == re.findall('^' + event + ' .*', a, re.M), event
        print(event, len(rows))
    assert actors == set(re.findall(r'CI_FEET ent (\d+) ', b))
    slots = set(re.findall(r'Zombie Survive: corpse slot (\d+)', b))
    assert len(slots) == 6
    live = {}
    bodies = {}
    since = None
    for block in b.split('om_entdump: real ')[1:]:
        stamp = re.search(r'game time ([\d.]+)', block)
        assert stamp
        time = float(stamp[1])
        models = {e: h for e, h, flags in re.findall(
            r'  ent (\d+) org\([^)]+\) ang\([^)]+\) frame (\d+) flags (\w+) alpha 1\b', block)
                  if int(flags, 16) & 0x400000 and int(h) and e in actors | slots}
        if not live and actors <= models.keys():
            live = models
            assert len(set(live.values())) == 6
        if live:
            assert len(models) == 6 and set(models.values()) == set(live.values()), (time, models)
            assert all(models[e] == live[e] for e in actors & models.keys()), time
        if since is None and slots <= models.keys():
            since, bodies = time, models
        if bodies:
            assert models == bodies, time
    assert live and since is not None and time - since >= 30
    print('Ghoul handles', sorted(live.values()), 'bodyque', since, 'to', time)
    print('PASS', sorted(set(skins)))


if __name__ == '__main__':
    check(*sys.argv[1:])
