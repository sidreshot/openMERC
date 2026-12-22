#!/usr/bin/python3
"""Check two real clients on the dm/nycctf1 Survival preview (maxclients 2).

Set om_botdebug 4, om_survival_wave_hud 1, om_survival_personal_wallet 1
(or 0 for --control) before map. Use a 60-second pause and flood_killdelay 0.
PeerTwo joins HostOne before wave 1 clears. Near the base, press use once
before and once after the clear, kill/respawn, buy again and kill/respawn.
Have HostOne use om_survival_test_buy ammo near the base after the clear.
Keep the host alive and neither player credited with a kill. Supply the
server and remote stdout logs, not two copies of the listen-server log.
"""
import argparse
import re
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('host', type=Path)
parser.add_argument('peer', type=Path)
parser.add_argument('--control', action='store_true')
args = parser.parse_args()
host, peer = (p.read_text(errors='replace') for p in (args.host, args.peer))
assert 'ShutdownGame' in host and 'Shutting down input' in peer
for log in (host, peer):
    assert 'PeerTwo has entered the game!' in log
    assert log.count('PeerTwo killed himself') == 2
    assert 'SnapPosition' not in log and 'overflowed' not in log
clear = 'Zombie Survive: wave 1 cleared, intermission'
assert host.count(clear) == 1
assert host.index('PeerTwo has entered') < host.index(clear)
assert 'test buy ammo -> OK, wallet 300 -> 150' in host
wallets = re.findall(r'CI_WALLET t [\d.]+ slot (\d+) balance (\d+)', host)
purchases = re.findall(r'SHOP: .*?9MM -\$150 \(\$(\d+)\)', peer)
if args.control:
    assert not wallets and not purchases
    assert 'YOU HAVE $0' in peer and 'YOU HAVE $100' in peer
else:
    assert wallets == [('1', '200'), ('2', '200'), ('2', '150'), ('2', '0')], wallets
    assert purchases == ['50', '0'], purchases
    assert '9MM FULL' in peer
    assert host.count('reserve 200 owned') >= 2
print(args.host.parent.parent.name, 'wallets', wallets, 'peer purchases', purchases, 'host 300 -> 150')
