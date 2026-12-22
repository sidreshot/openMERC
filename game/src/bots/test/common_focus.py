#!/usr/bin/python3
"""Check paired host/stdout.log and peer/stdout.log runs on dm/nycctf1.
Use common_floors.cfg with crowd flags, focus, series, god mode on both,
om_botdebug 5, om_shotdebug 1, fixedtime 16667; remove scheduled moves.
HostOne starts at 168 -96 40 180. PeerTwo connects before t10, moves to
320 -704 164 180 0 at c17, fires c18..19.3 and c25..26.3, quits c32.
Or swap: host starts at
168 1566 32 180; peer moves to 168 -96 24 90 -70 at c11.5, fires c12.5..13.5
and quits c22. Host moves to the upper walk at t17, fires t18..19.3 and
t25..26. Host quits t51. Use om_after t on host and c on remote client.
Damage variant of swap: host moves to 32 -93 24 0 10 at t17, fires only
t18..18.25 and moves to the upper walk at t25. Enable common_hurt_alert.
"""
import argparse
import re
from pathlib import Path


def check(run):
    host, peer = [(run / role / 'stdout.log').read_text(errors='replace')
                  for role in ('host', 'peer')]
    # Drop is synchronous; the disconnect broadcast reaches the console later.
    before, left, after = host.partition('SV_DropClient: client 1 ')
    logs = (host + peer).replace('NET_Socket ERROR: getaddrinfo:Address family for hostname not supported', '')
    if (not left or 'PeerTwo disconnected' not in after or 'ShutdownGame' not in after or
            'PeerTwo has entered the game!' not in before or 'godmode ON' not in peer or
            'godmode ON' not in before or re.search('ERROR:|SnapPosition|ZOMBIE WINS', logs)):
        raise ValueError('incomplete two-client session or engine error')
    swap = 'omsetpos 168.0 -96.0' in peer
    prey = '2' if swap else '1'
    if swap and 'omsetpos 32.0 -93.0' in before:
        shot = re.search(r'OMBULLET player .*? hp (\d+)->(\d+)', before)
        hurt = re.search(r'CI_HURT ent (\d+) target (\d+) t ([\d.]+)', before)
        if not shot or not hurt or not 0 < int(shot[2]) < int(shot[1]):
            raise ValueError('missing nonlethal hit')
        recover = re.search(rf'CI_STATE ent {hurt[1]} (?:attack|chase) t ([\d.]+)', before[hurt.end():])
        if hurt[2] != prey or not recover or round(float(recover[1]) - float(hurt[3]), 2) != 0.20:
            raise ValueError('hit changed target or stagger duration')
    else:
        if 'omsetpos 320.0 -704.0' not in (before if swap else peer):
            raise ValueError('distractor not on upper walk')
        shot = re.search(r'OMBULLET worldspawn .*?end \(-831 -\d+ ', before)
        if not shot:
            raise ValueError('no upper walk shot into wall')
    frames = re.compile(r'CI_FRAME ent (\d+) state \w+ t ([\d.]+).*?target (\d+)')
    hits = re.compile(r'CI_HIT ent (\d+) target (\d+) t ([\d.]+)')
    start = before[:shot.start()]
    during = before[shot.end():]
    pack = {ent for ent, t, target in frames.findall(start) if target == prey and float(t) >= 16}
    if len(pack) != 4 or not any(target == prey for _, target, _ in hits.findall(start)):
        raise ValueError('expected four pursuers and melee before distraction')
    tracking = frames.findall(during)
    lost = {ent for ent, _, target in tracking if target != prey}
    if lost:
        raise ValueError(f'lost target {prey} after shot: {sorted(lost)}')
    strikes = [ent for ent, target, _ in hits.findall(during) if target == prey]
    if {ent for ent, _, _ in tracking} != pack or set(strikes) != pack:
        raise ValueError('missing pursuit or melee after shot')
    result = f'kept {prey}: {len(pack)} infected, {len(strikes)} hits after shot'
    if swap:
        new = {ent for ent, t, target in frames.findall(after) if target == '1' and float(t) >= 28}
        late = [ent for ent, target, _ in hits.findall(after) if ent in pack and target == '1']
        if new != pack or set(late) != pack or any(target == '2' for _, _, target in frames.findall(after)):
            raise ValueError(f'failed handover after disconnect: {sorted(new)}, hits={len(late)}')
        result += f'; switched to 1: {len(new)} infected, {len(late)} hits'
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('runs', type=Path, nargs='+')
    failed = False
    for run in parser.parse_args().runs:
        try:
            print(run.name, 'PASS', check(run))
        except ValueError as error:
            print(run.name, 'FAIL', error)
            failed = True
    raise SystemExit(int(failed))
