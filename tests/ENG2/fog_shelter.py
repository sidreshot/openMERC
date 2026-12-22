#!/usr/bin/python3
"""sib1 radial fog, 480x270, no HUD, snow or HDR adaptation. om_fxview x y z pitch yaw 0 0:
0: -1940 -2500 65 5 0; 1: -1100 -2500 65 4 180; 4: -1180 -1820 -376 2 270;
5: -1610 -2120 -70 0 285; 6: -2944 -3000 75 8 90 (outdoors).
At each view switch (gl_fogmode,r_om_fogshelter) through (0,0),(2,0),(0,1),(0,0).
omshot f{view}{phase}{frame}, two frames per phase, starting after two frames.
Pass the -user directory. Requires ImageMagick.
"""
from pathlib import Path
from statistics import mean
import subprocess
import sys

shots = Path(sys.argv[1]) / 'scrnshot'
for view in (0, 1, 4, 5, 6):
    samples = []
    for phase in range(4):
        for frame in range(2):
            image = shots / f'f{view}{phase}{frame}.tga'
            gray = subprocess.check_output(['magick', str(image), '-crop', '120x48+180+105',
                                            '-colorspace', 'Gray', '-depth', '8', 'gray:-'])
            assert len(gray) == 120 * 48
            samples.append(mean(gray))
    print(view, 'original / disabled / sheltered / original:', [round(x, 2) for x in samples])
    for i in range(2):
        old, clear, new, restored = samples[i::2]
        assert abs(old - restored) < 4, 'toggle failed to restore fog'
        assert abs(old - clear) > 6, 'missing original fog'
        assert abs(new - (old if view == 6 else clear)) < 5, 'outdoor fog lost or indoor haze remains'
