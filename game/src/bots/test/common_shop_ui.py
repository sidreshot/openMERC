#!/usr/bin/python3
"""Check common_shop_ui.cfg on nycctf1. Render during key events and wave start.
For --text set om_shop_ui 0 and omit om_keyevent lines. For --peer run the
common_shop.py peer scene with om_shop_ui 1 only on the buyer. Use right,
down, enter for 9mm, then right, right, enter for armor. Keep both logs.
For --sound run solo with om_survival_shop_sound 1, s_disable 0, s_om_debug 12.
"""
import argparse
from pathlib import Path
import re

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('host', type=Path)
group = parser.add_mutually_exclusive_group()
group.add_argument('--text', action='store_true')
group.add_argument('--peer', type=Path)
group.add_argument('--sound', action='store_true')
group.add_argument('--tab', action='store_true', help='check common_shop_tab.cfg')
args = parser.parse_args()


def load(path):
    data = path.read_text(errors='replace')
    for line in data.splitlines():
        if line != 'NET_Socket ERROR: getaddrinfo:Address family for hostname not supported':
            assert not re.search(r'ERROR:|SnapPosition|overflowed|@shop1 |unknown key|Segmentation fault', line), line
    return data


host = load(args.host)
assert 'ShutdownGame' in host
buyer = load(args.peer) if args.peer else host
ui = re.findall(r'^SHOP_UI (.*)$', buyer, re.M)
receipts = re.findall(r'^SHOP: (.*)$', buyer, re.M)
print(args.host.parent.name, ui, receipts)
opened = 'open 29 offers'
closed = 'closed during waves'
ammo = '9mm +68 -$102 ($198)'
armor = 'armor +50 -$100 ($98)'
if args.tab:
    assert ui == [opened, 'select 0 pistol', 'select 1 knives', 'select 2 flash',
                  'select 3 armor', 'select 0 knife', 'select 3 armor', 'select 0 knife', 'close escape']
    before, panel = host.split('SHOP_UI open')
    inside, after = panel.split('SHOP_UI close escape')
    assert [part.count('TAB_OUTSIDE') for part in (before, inside, after)] == [1, 0, 1]
    assert not receipts
elif args.text:
    assert not ui and receipts == ['$300 | cmd ombuy <name>'] * 3 + [closed]
    assert len(re.findall(r'^  \w+ x\d+ \$\d+$', host, re.M)) == 87
elif args.peer:
    assert 'SHOP_UI' not in host and 'SHOP: shotgun +1 -$300 ($0)' in host
    assert 'Shutting down input' in buyer and 'PeerTwo killed himself' in buyer
    assert ui == [opened, 'select 1 knives', 'select 1 9mm', 'select 2 flash', 'select 3 armor', 'close inactive']
    assert receipts == [closed, ammo, armor] and 'slot 2 balance 98' in host
else:
    assert ui == [opened, 'select 0 flame', 'select 1 knives', 'select 1 9mm',
                  'select 2 flash', 'select 2 sentry', 'select 3 armor',
                  'close escape', opened, 'close inactive', opened, 'close inactive']
    assert receipts == [ammo, 'insufficient funds ($198)', armor, closed]
    assert ' reserve 200 owned ' in host
    assert host.index('omsetpos 0.0 2176.0') < host.index('SHOP_UI close inactive') < host.index('Zombie Survive: wave 2 started')
    assert host.rindex('SHOP_UI close inactive') > host.index('Zombie Survive: wave 2 started')
    if args.sound:
        assert 'items/pick-ups/ammo.wav' not in host.lower()
        events = re.findall(r'^SHOP: (.*)$|^OMsnd: .*? start (weapons/gpistol/cock\.wav|dm/armorpu\.wav) ent 1 ',
                            host[host.index('SHOP_UI open'):], re.M)
        assert [a or b for a, b in events] == [ammo, 'weapons/gpistol/cock.wav', receipts[1],
                                              armor, 'dm/armorpu.wav', closed], events
