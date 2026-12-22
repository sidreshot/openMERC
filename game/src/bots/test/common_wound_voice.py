#!/usr/bin/python3
"""common_voice.py scene, hurt_alert, plant, mobile, focus, feet, corpse,
no_pickup and om_shotdebug 1. No survivor moves except at t10.8:
cmd omsetpos 168 -96 24 174 20. Fire from t14.1 to t20, quit t22.
With om_survival_common_leg_wound 1, use yaw 166 pitch 23: a thigh
hit keeps the first victim's corpse out of the line to the caller.
Use --early with yaw 211 pitch 7 and fire from t11.6 to t20 instead.
Use --clear without moves or shots, om_survival_wave_pause 90 and
om_after t14.9 "set om_survival_test_clear_zombies 1" to kill the caller mid-call.
Check actual mixer starts, not precaches or hurt notifications alone.
"""
import argparse
import re
from pathlib import Path


def check(path, early, clear):
    text = path.read_text(errors='replace')
    if ('ShutdownGame' not in text or 'writing the output to' not in text or
            re.search(r'ERROR:|SZ_GetSpace: overflow|SnapPosition|ZOMBIE WINS', text)):
        raise ValueError('incomplete capture')
    calls = re.findall(r'CI_HEARD ent (\d+) caller (\d+) target 1 t (\S+)', text)
    if len(calls) != 3 or len({row[1:] for row in calls}) != 1:
        raise ValueError('wrong alert scene')
    caller = calls[0][1]
    pack = {caller} | {row[0] for row in calls}
    hits = re.findall(r'CI_HURT ent (\d+) target 1 t (\S+) from \w+', text)
    wounds = [e for e, _ in hits]
    hp = re.findall(r'OMBULLET player .*? hp (\d+)->(-?\d+)', text)
    if len(wounds) != len(hp) or (not hp and not clear) or len(pack) != 4:
        raise ValueError('missing bullet or victim')
    killed = [e for e, (_, left) in zip(wounds, hp) if int(left) <= 0]
    if clear:
        if wounds or 'test cleared wave 1' not in text:
            raise ValueError('wrong wave clear')
        killed = sorted(pack)
    elif len(killed) != (1 if early else 2):
        raise ValueError(f'wrong deaths {killed}')
    if len(killed) != text.count('Zombie Survive: corpse slot '):
        raise ValueError('missing body transfer')
    events = [(name, ent, vol, pos) for name, ent, vol, pos in re.findall(
        r'start (\S+) ent (\d+) ch 2 vol (\d+) .*? at (.*?), listener', text) if ent in pack]
    dogs = [name for name, *_ in events if 'enemy/dog/' in name]
    cuts = re.findall(rf'cut .*?scream1\.wav ent {caller} ch 2 at (\d+) of (\d+)', text)
    death = [e for name, e, vol, pos in events if '/choke' in name and vol == '255' and pos != '(entity)']
    print(path.parent.name, 'wounds', wounds, 'kills', killed, 'dogs', dogs, 'call cuts', cuts, 'death voices', death)
    if dogs or (cuts and not clear) or death != killed:
        raise ValueError('canine voice, interrupted call or misplaced death sound')
    for block in re.split(r'OMsnd: \[p=\d+ cl=\d+\] start ', text)[1:]:
        start = re.match(r'(\S+) ent (\d+) ch 2 vol 255 ', block)
        if start and start[2] in pack:
            gain = re.search(rf'voice \d+: {re.escape(start[1])} .* gain ([\d.]+)', block)
            if not gain or float(gain[1]) <= 0:
                raise ValueError(f'inaudible {start[1]} on {start[2]}')
    if [e for name, e, *_ in events if '/scream' in name] != [caller]:
        raise ValueError('missing or extra shriek')
    if clear:
        if len(cuts) != 1 or not 0 < int(cuts[0][0]) < int(cuts[0][1]):
            raise ValueError('death must interrupt the active shriek')
    elif early:
        if not any('/hit' in name and e in wounds and vol == '204' for name, e, vol, _ in events):
            raise ValueError('missing body pain voice outside the call')
    else:
        # A raised arm can take a half-damage bullet before the chest.
        # Require real wounds during Bot_ProtectCommonCall, not a fixed
        # number of rounds to kill a particular pose.
        start = float(calls[0][2])
        survived = [t for (e, t), (before, left) in zip(hits, hp)
                    if e == caller and start <= float(t) < start + 2 and 0 < int(left) < int(before)]
        if len(survived) < 2 or caller not in killed:
            raise ValueError(f'expected two nonlethal hits during call, then death; got {survived}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    scene = parser.add_mutually_exclusive_group()
    scene.add_argument('--early', action='store_true')
    scene.add_argument('--clear', action='store_true')
    parser.add_argument('logs', type=Path, nargs='+')
    args = parser.parse_args()
    failed = False
    for log in args.logs:
        try:
            check(log, args.early, args.clear)
        except ValueError as error:
            print('FAIL', error)
            failed = True
    raise SystemExit(int(failed))
