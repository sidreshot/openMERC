#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build optional inter-wave music in an external base/ (SPEC-110).

/usr/bin/python3 tools/survival_music.py /path/to/base 01.wav 02.wav 03.wav 04.wav
Pass stereo PCM16 WAVs in playback order. The game cycles them by cleared wave.
"""
import argparse
import sys
import wave
from array import array
from pathlib import Path

from formats.adp import encode


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', type=Path)
    parser.add_argument('tracks', nargs=4, type=Path)
    args = parser.parse_args()
    folder = args.base / 'sound/music/om_break'
    folder.mkdir(parents=True, exist_ok=True)

    for trigger, path in enumerate(args.tracks, 1):
        with wave.open(str(path), 'rb') as wav:
            rate, count = wav.getframerate(), wav.getnframes()
            if (wav.getnchannels(), wav.getsampwidth()) != (2, 2) or not 8000 <= rate <= 48000 or count < rate:
                parser.error(f'{path}: expected stereo PCM16, 8–48 kHz, at least one second')
            pcm = array('h', wav.readframes(count))
            if len(pcm) != 2 * count:
                parser.error(f'{path}: truncated WAV')
            if sys.byteorder != 'little':
                pcm.byteswap()
        # Short edge ramps avoid a click on a loop during a long shopping break.
        ramp = rate // 20
        for ch, side in enumerate('lr'):
            samples = pcm[ch::2]
            for i in range(ramp):
                samples[i] = samples[i] * i // ramp
                samples[-1-i] = samples[-1-i] * i // ramp
            # OMsnd plays 2*nbytes - 19 samples per channel (SPEC-040 §5.1).
            samples.extend([0] * 19)
            dest = folder / f'{side}{trigger}.adp'
            dest.write_bytes(encode(samples, rate))
        print(trigger, path.name, rate, count / rate, flush=True)


if __name__ == '__main__':
    main()
