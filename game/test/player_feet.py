#!/usr/bin/python3
"""Check listen-server stdout on dm/nycctf1 with om_player_feet_debug 1.
The second client must crouch and rise twice, jump, land, die and respawn.
Use an ordinary deathmatch with cheats 1 and no bots. After joining, run
cmd omsetpos 168 -96 24 180 0 on PeerTwo, then +movedown / -movedown
(hold at least 0.9 s, release for 1 s), repeat, +moveup / -moveup, then
cmd kill and +attack to respawn. Record the host until the peer stands again.

For --landing use dm/nycctf1, deathmatch 1, maxclients 6, om_botquota 3,
bot_fillserv 0, cheats 1, developer 1, om_player_feet_debug 1, om_shotdebug 1,
fixedtime 16667, cmd heretic at t10.7 and quit at t26. Schedule cmd ombot
every 0.1 s from t12.9 to t17.6 to sample the barrel against the view.
"""
import argparse
import math
import re
from pathlib import Path


def check(path):
    text = path.read_text(errors='replace')
    if ('ShutdownGame' not in text or 'PeerTwo has entered the game!' not in text or
            re.search(r'^ERROR:|SZ_GetSpace: overflow|SnapPosition|Segmentation fault', text, re.M)):
        print(path, 'incomplete connection or engine error')
        return False
    alive, death, after = text.partition('PeerTwo killed himself')
    respawn = re.findall(r'PM_FEET ent 2 .* ground 1 .* bolt (\S+) heels (\S+) (\S+)',
                         after.partition('PeerTwo disconnected')[0])
    if not death or not respawn:
        print(path, 'missing death or respawn')
        return False
    ok = True
    for row in respawn:
        bolt, left, right = map(float, row)
        if not (all(map(math.isfinite, (bolt, left, right))) and abs(bolt) <= 0.5 and min(left, right) >= 0):
            print(path, 'bad footing after respawn', row)
            ok = False
            break
    samples = re.findall(r'PM_FEET ent 2 t (\S+) anim (\S+) ground (\d) floor (\S+) lift \S+ '
                         r'bolt (\S+) heels (\S+) (\S+)', alive)
    rises = 0
    previous = ''
    jump = landed = False
    anchors, heels = [], []
    for t, anim, ground, floor, bolt, left, right in samples:
        if not all(math.isfinite(float(x)) for x in (floor, bolt, left, right)):
            return False
        if anim.startswith('cch_xcrouch_up') and previous != anim:
            rises += 1
        previous = anim
        if ground == '0':
            if rises >= 2 and float(floor) > 20:
                jump = True
            continue
        if jump and abs(float(floor)) < 1:
            landed = True
        anchors.append(abs(float(bolt)))
        heels.append(min(float(left), float(right)))
    print(path, 'rises', rises, 'landed', landed, 'ground samples', len(anchors),
          'max anchor error', max(anchors, default=None), 'min heel', min(heels, default=None))
    return ok and rises >= 2 and landed and len(anchors) >= 50 and max(anchors) <= 0.5 and min(heels) >= 0


def landing(path):
    text = path.read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search(r'ERROR:|overflow|SnapPosition', text):
        return False
    window = text.partition('PM_FEET ent 5 t 15.60 ')[2].partition('PM_FEET ent 5 t 16.40 ')[0]
    rows = re.findall(r'PM_FEET ent 5 t (\S+) anim \S+ ground (\d) floor (\S+) lift \S+ '
                      r'bolt (\S+) heels (\S+) (\S+)', window)
    dots = [float(x) for x in re.findall(r'OMBOT .* #5 bot 1 .* bardot (\S+)', window)]
    if ''.join(row[1] for row in rows) != '0001111' or not dots:
        print(path, 'missing jump, landing or barrel samples')
        return False
    heel = min(float(x) for row in rows[3:] for x in row[-2:])
    print(path, 'landing', rows[3][0], 'min heel', heel, 'min barrel dot', min(dots))
    return (all(math.isfinite(float(x)) for row in rows for x in row) and
            float(rows[0][2]) > 30 and abs(float(rows[3][2])) < 1 and heel >= 0 and
            all(abs(float(row[3])) <= 0.5 for row in rows) and
            len(dots) >= 6 and all(0.9 <= x <= 1 for x in dots) and 'OMBULLET ' in window)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--landing', action='store_true')
    parser.add_argument('logs', type=Path, nargs='+')
    args = parser.parse_args()
    test = landing if args.landing else check
    raise SystemExit(not all([test(path) for path in args.logs]))
