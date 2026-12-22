#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check a menu run starting on High, then Custom, High, Low, High,
Medium, High, Minimal, High. In Custom set the two terrain keys to 0/1.
After each change allow the renderer to restart, then issue:
echo LAND<n>;r_om_preset;r_om_terrain_smooth;r_om_natural_slopes;r_om_hdr_brightness
For --saved start with preset_applied 3, both keys off and brightness 1.17.
"""
from pathlib import Path
import re
import sys

log = Path(sys.argv[1]).read_text(errors='replace')
expected = ['311', '001', '311', '111', '311', '211', '311', '411', '311']
for i, want in enumerate(expected):
    _, marker, rest = log.partition(f'LAND{i}')
    assert marker, f'missing LAND{i}'
    part = rest.split('LAND', 1)[0]
    values = []
    for key in ('preset', 'terrain_smooth', 'natural_slopes', 'hdr_brightness'):
        match = re.search(fr'"r_om_{key}" is "([^"]+)"', part)
        assert match, (i, key)
        values.append(match[1])
    print(i, *values)
    assert ''.join(values[:3]) == want, (i, values, want)
    if i == 0 and '--saved' in sys.argv:
        assert float(values[3]) == 1.17, 'saved High reset unrelated tuning'

# Exiting the menu before loading any map must still save both switches.
cfg = Path(sys.argv[1]).with_name('config.cfg').read_text(errors='replace')
for key in ('terrain_smooth', 'natural_slopes'):
    assert f'set r_om_{key} "1"' in cfg, f'{key} not archived'
