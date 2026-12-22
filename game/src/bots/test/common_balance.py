#!/usr/bin/python3
"""Zombie Survive direct swipe regression, nycctf1 menu, fresh -user per run.
Set cheats 1, om_botdebug 5, g3_debug 1 and om_survival_common_balance 1
before exec menus/om_survival_preview.cfg. Schedule cmd omsetpos 114 584 69
-95 8 at t11.5, quit t29. For armour add cmd omsetpos 168 -96 40 0 0
t10.5, cmd gimme item_equip_armor 48 t10.7, cmd omsetpos 216 -96 40 0 0
t11.2. sk_toughness 4 gives 25 armour. For --god toggle cmd heretic at
t10.7 and t18.5; --control sets balance 0 instead. Use male survivor.
"""
import argparse
from pathlib import Path
import re


def check(path, args):
    text = path.read_text(errors='replace')
    # IPv4-only test hosts bind 127.0.0.1 for both socket families.
    for line in text.splitlines():
        if line == 'NET_Socket ERROR: getaddrinfo:Address family for hostname not supported':
            continue
        if re.search(r'ERROR:|overflow|SnapPosition|Segmentation fault', line):
            raise ValueError(line)
    if 'ShutdownGame' not in text or 'ALL SURVIVORS ARE DOWN' not in text:
        raise ValueError('incomplete combat run')
    hits = [int(n) for n in re.findall(r'CI_HIT ent \d+ target 1 t [\d.]+ damage (\d+)', text)]
    guards = re.findall(r'CI_GUARD target 1 hp (\d+) strike (\d+) left (\d+) armor (\d+)->(\d+)', text)
    if args.god:
        if not hits or hits[0] or 'godmode OFF' not in text:
            raise ValueError('no protected strike')
        while hits and not hits[0]:
            hits.pop(0)
    if len(hits) != len(guards) or len(hits) < 4:
        raise ValueError(f'missing strikes: {hits}, {guards}')
    hp, armor = 100, args.armor
    for hit, row in zip(hits, guards):
        raw = 30 if args.control else 21
        saved = 0 if args.control else min(9, armor)
        left = raw - saved
        # The death handler removes remaining armour and sets health to -1.
        after = armor - saved if hp > left else 0
        expected = (hp, raw, left, armor, after)
        if tuple(map(int, row)) != expected or (hp > left and hit != left):
            raise ValueError(f'{path}: {row} vs {expected}, observed loss {hit}')
        hp -= left
        armor = after
    if hp > 0:
        raise ValueError('missing lethal strike')
    print(path, 'contacts', len(hits), 'HP costs', [int(g[2]) for g in guards])


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('logs', nargs='+', type=Path)
    p.add_argument('--control', action='store_true')
    p.add_argument('--god', action='store_true')
    p.add_argument('--armor', type=int, default=0)
    args = p.parse_args()
    for path in args.logs:
        check(path, args)
