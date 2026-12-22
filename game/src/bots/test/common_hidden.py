#!/usr/bin/python3
"""dm/nycctf1 preview, om_botdebug 4+, hidden_spawn 0/1 matched logs.

Yard: test_player_spot "168 -320 24 -90"; keep the player there with
cmd omsetpos at t10.8. Queue: horde 0, maxclients 8, test_zombies_near_player
1 at "72 -96 24 0"; move to 0 2176 152 and disable near_player at t17.
Peer: second client in the yard through wave 2 start, host at base.
"""
import argparse
import re
from pathlib import Path


def read(path):
    text = Path(path).read_text(errors='replace')
    assert 'ShutdownGame' in text and 'Segmentation fault' not in text, path
    return text


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('control')
parser.add_argument('yard')
parser.add_argument('queue')
parser.add_argument('peer', nargs='?')
args = parser.parse_args()
control, yard, queue = map(read, (args.control, args.yard, args.queue))
for log in (control, yard):
    assert 'player 1 team 2 spawn (168 -320 24)' in log
for point in ('224 -600 25', '64 -544 25'):
    assert f't 10.00 at ({point})' in control, 'control did not reproduce'
    assert f't 10.00 at ({point})' not in yard, f'visible spawn at {point}'
    assert f'CI_SPAWN_DENY t 10.00 viewer 1 at ({point})' in yard
assert 'CI_SPAWN_DENY' not in control
assert 'CI_LIVE t 10.00 living 1 wave 1 spawned 1' in yard
# The post hides the centre, not the corner. Covering only the torso
# centre would incorrectly permit this reinforcement.
assert re.search(r'CI_SPAWN_DENY t 15\.00 viewer 1 at \(-96 -600 25\) '
                 r'eye .* probe \(-112 -584 37\)', yard)
for log in (yard, queue):
    assert 'SnapPosition' not in log and 'wave 1 cleared' not in log
    assert 'living 3 wave 1 spawned 3' in log
blocked = re.findall(r'CI_LIVE t (\S+) living (\d+) wave 1 spawned (\d+)', queue)
held = [(int(live), int(n)) for t, live, n in blocked if 11 <= float(t) <= 17]
assert len(held) >= 6 and set(held) == {(0, 0)}, held
assert 'CI_SPAWN_DENY t 10.00 viewer 1' in queue
print('yard: both exposed points denied; queue:', len(held), 'empty samples, then 3/3')
if args.peer:
    peer = read(args.peer)
    assert 'PeerTwo has entered' in peer and 'SnapPosition' not in peer
    second = peer.split('wave 2 started, size 6', 1)[1]
    assert re.search(r'CI_SPAWN_DENY t \S+ viewer 2 at \(416 -304 25\)', second)
    assert 'living 6 wave 2 spawned 6' in second.split('PeerTwo disconnected')[0]
    print('wave 2: remote survivor vetoed a candidate; full wave admitted')
