#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Bake the survival-zombie body: graft meso_player.ghb so the horde stops
moving like soldiers.

Recipe (docs/PLAN-zombie-anims.md, stage 2):
- every RUN the gaits use (trun, cch_r, rafraid): the whole arm chain is
  frozen — stock run cycles pump the arms and read as arm-waving;
- the shamble walk: the arm chain is frozen and the shoulders rotated
  forward — arms reach for the prey;
- idle/crouch-idle: shoulders forward a touch (the hunched reach).

Usage: ghb_bake.py IN.ghb OUT.ghb
"""

import sys

from ghb_codec import build_dirs
from ghb_write import graft

ARM_L = ('ABOLT_SHOULDER_L', 'GBOLT_CAP_CHEST_LBICEP_TIGHT', 'GBOLT_CAP_LBICEP_CHEST_TIGHT',
         'GBOLT_CAP_LBICEP_LFOREARM_T', 'GBOLT_CAP_LFOREARM_LBICEP_T', 'GBOLT_SHOULDER_LF', 'GBOLT_SHOULDER_LB')
ARM_R = ('ABOLT_SHOULDER_R', 'GBOLT_CAP_CHEST_RBICEP_TIGHT', 'GBOLT_CAP_RBICEP_CHEST_TIGHT',
         'GBOLT_CAP_RBICEP_RFOREARM_T', 'GBOLT_CAP_RFOREARM_RBICEP_T', 'GBOLT_SHOULDER_RF', 'GBOLT_SHOULDER_RB')

RUNS = ('STD_TRUN_N_A_N', 'CCH_R_N_PK_N', 'STD_RAFRAID_N_N_N', 'CCH_LRUN_FWD_P_2')


def recipe():
    edits = []
    for seq in RUNS:
        for node in ARM_L + ARM_R:
            edits.append(('freeze', seq, node))
    for node in ARM_L + ARM_R:
        edits.append(('freeze', 'STD_ASHUFFLE_N_P_A', node))
    edits.append(('rot', 'STD_ASHUFFLE_N_P_A', 'ABOLT_SHOULDER_L', 'x', -60.0))
    edits.append(('rot', 'STD_ASHUFFLE_N_P_A', 'ABOLT_SHOULDER_R', 'x', -60.0))
    for seq in ('CCH_A_FWD_P_2',):
        edits.append(('rot', seq, 'ABOLT_SHOULDER_L', 'x', -30.0))
        edits.append(('rot', seq, 'ABOLT_SHOULDER_R', 'x', -30.0))
    return edits


if __name__ == '__main__':
    if len(sys.argv) != 3:
        print(__doc__)
        sys.exit(1)
    with open(sys.argv[1], 'rb') as f:
        data = f.read()
    out, report = graft(data, recipe(), build_dirs())
    for line in report:
        print(line)
    with open(sys.argv[2], 'wb') as f:
        f.write(out)
    print('wrote %s (%d bytes)' % (sys.argv[2], len(out)))
