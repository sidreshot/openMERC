#!/usr/bin/python3
"""Check sib1 High, 384x216, with ImageMagick. In a fresh -user skip the intro
(sv_jumpcinematic 1), hide gun/HUD, heretic; ninja; phantom; omsetpos -2944 -3000 40 90 8.
At 100 ms spacing omshot f00..f06 (stock), f10..f16 (r_om_radialfog 1),
f20..f26 (r_om_volfog 0), f30..f36 (volfog back on), f40..f46 (radial off).
With radial on turn yaw 54..126 in steps of 4; omshot p00..p18. Leave snow on.
--angles instead: 480x270, fov 95 horplus 1, r_om_snow 0, r_om_hdr_adapt_strength 0,
r_om_radialfog 1. om_fxview "-2944 -3000 75 8 YAW 0 0" at yaw 90, 66, 114.
For each angle switch gl_fogmode 2/0/2, omshot v{angle}{phase}{frame} (0-based,
three frames each, 100 ms apart, allow 200 ms to settle after each switch).
--high with --angles: start on High without forcing fog in the script. Query
r_om_preset, r_om_volfog, r_om_fogpix, r_om_radialfog, r_om_radialsky,
gl_fogmode and r_om_volfog_intensity after spawn, before toggling gl_fogmode.
Save stdout as log. Test fresh and previously applied High separately.
--default: omit preset and fog overrides at launch; also repeat on saved lower tiers.
"""
import re
import statistics
import subprocess
import sys
from pathlib import Path

shots = Path(sys.argv[1]) / 'scrnshot'

if '--high' in sys.argv or '--default' in sys.argv:
    log = (shots.parent / 'log').read_text(errors='replace')
    preset = 3 if '--high' in sys.argv else None
    for key, target in [('r_om_preset', preset), ('r_om_volfog', 1), ('r_om_fogpix', 1),
                        ('r_om_radialfog', 1), ('r_om_radialsky', 1), ('gl_fogmode', 0),
                        ('r_om_volfog_intensity', None)]:
        match = re.search(fr'"{key}" is "([^"]+)"', log)
        assert match, f'missing startup query: {key}'
        value = float(match[1])
        print(key, value)
        if key == 'r_om_preset' and target is None:
            assert value in range(5), value
        else:
            assert (value > 0 if target is None else value == target), (key, value, target)


if '--angles' in sys.argv:
    # The same shaded underside of the bridge, projected at three yaw angles.
    gains = []
    for i, (x, y) in enumerate(((262, 118), (191, 119), (346, 121))):
        samples = []
        for k in range(3):
            values = []
            for j in range(3):
                image = shots / f'v{i}{k}{j}.tga'
                gray = subprocess.check_output(['magick', str(image), '-colorspace', 'Gray', '-depth', '8', 'gray:-'])
                assert len(gray) == 480 * 270
                values.append(statistics.mean(gray[r*480+c] for r in range(y, y+3) for c in range(x, x+9)))
            samples.append(statistics.mean(values))
        print('bridge', i, 'off / radial / off:', [round(v, 2) for v in samples])
        assert abs(samples[0] - samples[2]) < 5, 'off did not recover'
        gains.append(samples[1] - (samples[0] + samples[2]) / 2)
    assert min(gains) > 25, 'missing fog on bridge'
    assert max(gains) - min(gains) < 8, 'fog changes with yaw'
    sys.exit(0)


def sample(name):
    gray = subprocess.check_output(['magick', str(shots / (name + '.tga')),
                                    '-resize', '384x216!', '-colorspace', 'Gray', '-depth', '8', 'gray:-'])
    assert len(gray) == 384 * 216
    bright = 100 * sum(v > 215 for v in gray) / len(gray)
    # Near snow and distant shaded bend, not the sky or the torch.
    def patch(x, y):
        return statistics.mean(gray[j*384+i] for j in range(y, y+16) for i in range(x, x+24))
    return bright, patch(180, 192), patch(176, 97)


for phase in (1, 2, 3):
    frames = [sample(f'f{phase}{j}') for j in range(7)]
    print(phase, 'white %, near Y, bend Y:', [[round(v, 2) for v in row] for row in frames])
    assert max(row[0] for row in frames) < 5, 'white tiles on the snow path'
turn = [sample(f'p{j:02}')[0] for j in range(19)]
print('turn white %:', [round(v, 2) for v in turn])
assert max(turn) < 5, 'white tiles during yaw'
