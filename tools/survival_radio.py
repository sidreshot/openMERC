#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate optional Zombie Survive radio calls in STAGING/base/sound/radio.
Requires FFmpeg built with libflite. No game audio or network access needed.
"""
import argparse
import subprocess
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', type=Path)
    out = parser.parse_args().base / 'sound' / 'radio'
    out.mkdir(parents=True, exist_ok=True)
    # Key click, narrow speaker bandwidth and a low hiss gated by the voice.
    mix = ('[0:a]adelay=105:all=1,apad=pad_dur=0.08,'
           'acompressor=threshold=0.075:ratio=5:makeup=2.8,volume=1.4[v];'
           '[v][1:a][2:a]amix=inputs=3:duration=first:normalize=0,'
           'highpass=f=390,lowpass=f=3150,alimiter=limit=0.88:level=0')
    for side, entry in [('west', 'West stairs'), ('east', 'East gallery'), ('fog', None)]:
        lines = [('call', f'First pack. {entry}! Watch our six.'),
                 ('change', f'Correction. {entry}!')] if entry else [
                 ('call', 'Fog rolling in. Move guns closer to the entrances!')]
        for phase, line in lines:
            subprocess.run([
                'ffmpeg', '-loglevel', 'error', '-nostdin', '-n',
                '-f', 'lavfi', '-i', f"flite=text='{line}':voice=rms",
                '-f', 'lavfi', '-i', 'anoisesrc=color=white:seed=88:amplitude=0.011',
                '-f', 'lavfi', '-i', 'sine=frequency=1160:duration=0.071',
                '-filter_complex', mix, '-ar', '22050', '-ac', '1', '-c:a', 'pcm_s16le',
                out / f'{phase}_{side}.wav'], check=True)


if __name__ == '__main__':
    main()
