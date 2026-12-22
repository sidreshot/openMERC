#!/usr/bin/python3
"""Check common_shop_lm.cfg. For --off use the text scene with shop_lm off."""
import argparse
import re
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('logs', nargs='+', type=Path)
mode = parser.add_mutually_exclusive_group()
mode.add_argument('--text', action='store_true')
mode.add_argument('--off', action='store_true')
args = parser.parse_args()
for path in args.logs:
    log = path.read_text(errors='replace')
    assert 'ShutdownGame' in log and 'Zombie Survive: wave 1 cleared, intermission' in log
    assert not re.search(r'SnapPosition|overflowed|Segmentation fault|@shop1 |unknown key', log)
    ui = re.findall(r'^SHOP_UI (.*)$', log, re.M)
    receipts = re.findall(r'^SHOP: (.*)$', log, re.M)
    plants = re.findall(r'^OMMINE (\d+) plant at ', log, re.M)
    print(path.parent.name, ui, receipts, 'plants', plants)
    expected = ['closed during waves']
    if args.text or args.off:
        assert not ui
        expected.append('$300 | cmd ombuy <name>')
        offers = re.findall(r'^  (\w+) x\d+ \$\d+$', log, re.M)
        assert len(offers) == len(set(offers)) == (29 if args.off else 30)
        assert ('lm' in offers) == (not args.off) and 'c4' in offers
        if args.text:
            assert '  c4 x1 $150\n  lm x1 $150\n' in log
    else:
        assert ui == ['open 30 offers', 'select 1 knives', 'select 2 flash', 'select 2 c4',
                      'select 2 lm', 'close escape']
    if args.off:
        assert receipts == expected + ['unknown offer', 'c4 +1 -$150 ($150)', 'unknown offer']
        assert not plants
    else:
        assert receipts == expected + ['lm +1 -$150 ($150)', 'c4 +1 -$150 ($0)', 'insufficient funds ($0)']
        assert len(plants) == 1 and f'OMMINE {plants[0]} armed ' in log
