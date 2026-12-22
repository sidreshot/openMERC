#!/usr/bin/python3
"""Check common_shop.cfg stdout, or use --control with the shop disabled.

For --peer PEER_LOG HOST_LOG, start a 2-player preview as in common_wallet.py
with shop enabled. PeerTwo tries 9mm during combat, uses the shop in the
break, buys 9mm and armor and respawns. HostOne independently buys a shotgun.
Use cmd ominv on both after buying. --fire checks a solo run buying a shotgun
instead of the scripted offers, selecting weapon 4 and firing once, with
cmd ominv before and after the shot.
"""
import argparse
import re
from pathlib import Path


def load(path):
    log = path.read_text(errors='replace')
    for line in log.splitlines():
        if line == 'NET_Socket ERROR: getaddrinfo:Address family for hostname not supported':
            continue  # IPv6 bind on an IPv4-only loopback test
        assert not re.search(r'ERROR:|SnapPosition|overflowed|Segmentation fault', line), line
    return log


def shop(log):
    return re.findall(r'^SHOP: (.*)$', log, re.M)


def catalogue(log):
    groups = re.findall(r'^(Weapons|Ammo|Equipment|Protection):$', log, re.M)
    assert groups == ['Weapons', 'Ammo', 'Equipment', 'Protection'], groups
    names = re.findall(r'^  (\w+) x[1-9]\d* \$[1-9]\d*$', log, re.M)
    assert len(names) == len(set(names)) == 29, names


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('host', type=Path)
mode = parser.add_mutually_exclusive_group()
mode.add_argument('--control', action='store_true')
mode.add_argument('--peer', type=Path)
mode.add_argument('--fire', action='store_true')
args = parser.parse_args()
host = load(args.host)
assert 'ShutdownGame' in host
clear = host.index('Zombie Survive: wave 1 cleared, intermission')
closed = 'closed during waves'
listing = '$300 | cmd ombuy <name>'
shotgun = 'shotgun +1 -$300 ($0)'
receipts = shop(host)
reserves = re.findall(r'^ominv: .*? reserve (\d+) owned ', host, re.M)
if args.peer:
    peer = load(args.peer)
    assert 'Shutting down input' in peer and 'PeerTwo killed himself' in peer
    assert host.index('PeerTwo has entered the game!') < clear
    wallets = re.findall(r'CI_WALLET t [\d.]+ slot (\d+) balance (\d+)', host)
    assert wallets == [('1', '200'), ('2', '200'), ('2', '98')], wallets
    catalogue(peer)
    assert shop(peer) == [closed, listing, '9mm +68 -$102 ($198)', 'armor +50 -$100 ($98)'], shop(peer)
    assert receipts == [shotgun] and '200' in reserves and 'owned 1 3 8 13 14 ' in host
    print('peer', wallets, shop(peer))
elif args.control:
    assert 'test buy ammo -> OK, wallet 200 -> 50' in host[:clear]
    assert receipts == ['+100 9MM -$150 ($50)'], receipts
    assert reserves == ['132', '200', '200'], reserves
else:
    start = host.index('Zombie Survive: wave 2 started', clear)
    assert 'test buy ammo -> REFUSED, wallet 200 -> 200' in host[:clear]
    assert shop(host[:clear]) == shop(host[start:]) == [closed], receipts
    catalogue(host[clear:start])
    purchases = ['move closer to the base', listing]
    if args.fire:
        purchases.append(shotgun)
        assert re.findall(r'weapon 8 clip (\d+)/8', host) == ['8', '7']
    else:
        purchases.extend(['unknown offer', 'armor +50 -$100 ($200)', 'unknown offer',
                          '9mm +68 -$102 ($98)', '9mm already owned or full ($98)',
                          'armor +49 -$98 ($0)', 'insufficient funds ($0)', 'insufficient funds ($0)'])
        assert reserves == ['132', '132', '200'], reserves
    assert shop(host[clear:start]) == purchases, receipts
print(args.host.parent.name, 'reserve', reserves, 'receipts', receipts)
