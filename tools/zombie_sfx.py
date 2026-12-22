#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Prepare a private Zombie Survive bank from the user's Zombie Pack v1 ZIP.

Audio: Cyber Apps, https://cyberofficial.itch.io/sfx-pack (credit required).
Pass sfx-pack-zombie_sfx.zip and a fresh staging base. Requires ffmpeg.
The archive is never unpacked or modified. No samples belong in git.
"""
import argparse
from array import array
from functools import lru_cache
import math
from pathlib import Path
import subprocess
import sys
import wave
from zipfile import ZipFile

RATE = 22050
FOLDERS = dict(i='idle', g='Growls', a='agro', h='howls', m='misc', e='Eating')
# Source and cut in 50 ms intervals. Four takes per register (low, middle,
# raspy). Avoid starting long takes on their silent lead-in. No loops.
CUTS = {
    'idle': ('i6:1-28 i7:1-36 i11:7-44 g6:3-31 '
             'i1:37-77 i3:2-35 i4:3-34 i9:25-56 '
             'i5:4-34 i8:14-53 i10:13-53 i2:3-18'),
    'cry': ('a14:54-81 a15:5-32 g8:57-86 a10:77-107 '
            'a5:79-108 a9:9-29 a2:4-34 a16:173-195 '
            'a12:20-50 a17:86-116 a11:52-76 a8:124-151'),
    'rush': ('g6:32-47 g5:6-25 g10:9-26 g2:16-27 '
             'g1:149-169 g3:26-41 g7:126-142 a8:81-101 '
             'a7:14-32 a6:29-48 g4:12-29 m4:28-45'),
    'strike': ('g6:76-89 g10:26-37 g5:59-71 g8:9-21 '
               'a16:142-154 a10:18-28 g3:40-52 m3:0-12 '
               'a4:6-17 a1:67-78 a3:149-161 a13:7-20'),
    'swipe': ('g6:241-253 g2:27-39 g5:312-323 m7:89-102 '
              'g7:176-189 a14:1-13 a16:46-59 m12:1-14 '
              'a17:26-38 a4:288-301 a7:70-82 m17:3-16'),
    'death': ('g6:247-280 g2:17-45 m7:90-118 m8:28-57 '
              'm6:23-57 m24:14-45 m22:15-54 a15:69-91 '
              'm13:139-166 m10:30-54 m23:31-48 a16:181-202'),
    'pain': ('g8:1-15 g5:83-96 g7:27-41 g3:149-164 '
             'm1:14-29 m21:3-18 a9:40-54 a3:180-195 '
             'm18:2-16 m2:34-46 m5:39-53 a17:8-16'),
    'answer': ('g6:207-223 g5:131-148 g10:32-50 g1:26-45 '
               'a16:100-118 a8:42-61 g7:48-66 m3:27-45 '
               'm14:156-175 m15:89-109 m11:121-140 m16:18-38'),
    'alarm': ('g8:1-30 g10:22-50 g6:7-31 g2:17-40 '
              'g3:147-174 a10:57-77 a14:23-51 g7:142-170 '
              'm9:29-56 a13:44-74 m4:32-59 a12:54-80'),
    # Short transients under real claw damage, never chewing during a miss.
    'flesh': ('e12:6-13 e3:196-203 e2:14-22 e4:61-69 '
              'e6:43-51 e5:75-82 e10:109-117 e13:6-13 '
              'e7:119-126 e9:16-22 e8:18-25 e1:14-21'),
}
# Sustained howls alone mask the pursuit. Keep just a low layer under a call.
HOWLS = 'h1:1-30 h2:32-59 h5:2-31 h10:9-39 h4:3-32 h9:50-70 h6:2-32 h8:77-99 h7:2-32 h3:76-96 h8:250-274 h9:1-28'.split()


@lru_cache(maxsize=12)
def source(archive, key):
    folder = FOLDERS[key[0]]
    name = f'v1/{folder}/wav/{folder.lower()}_{int(key[1:]):02}.wav'
    info = archive.getinfo(name)
    if not 0 < info.file_size < 8_000_000:
        raise ValueError(name)
    pcm = subprocess.run(['ffmpeg', '-v', 'error', '-f', 'wav', '-i', 'pipe:0', '-ac', '1',
                          '-af', 'highpass=f=55', '-ar', str(RATE), '-f', 's16le', 'pipe:1'],
                         input=archive.read(info), check=True, stdout=subprocess.PIPE).stdout
    samples = array('h', pcm)
    if sys.byteorder != 'little':
        samples.byteswap()
    return samples


def cut(archive, spec):
    key, span = spec.split(':')
    start, stop = (int(s) * RATE // 20 for s in span.split('-'))
    data = source(archive, key)[start:stop]
    if len(data) != stop - start:
        raise ValueError(spec)
    # Match the loudest 100 ms, not the noise floor or individual transients.
    block = RATE // 10
    rms = max(math.sqrt(sum(s*s for s in data[i:i+block]) / block) for i in range(0, len(data), block))
    if rms < 250:
        raise ValueError(f'quiet cut: {spec}')
    gain = min(6000 / rms, 26000 / max(map(abs, data)))
    return [v * gain for v in data]


def build(archive, base):
    root = base / 'sound/infected/react'
    root.mkdir(parents=True, exist_ok=False)
    for role, specs in CUTS.items():
        for index, spec in enumerate(specs.split(), 1):
            samples = cut(archive, spec)
            if role == 'cry':
                howl = cut(archive, HOWLS[index-1])[:len(samples)]
                for i, v in enumerate(howl):
                    samples[i] += .19 * v * min(1, (len(howl) - 1 - i) / (RATE * .12))
            end = len(samples) - 1
            tail = min(.32 if role == 'death' else .14, .30 * end / RATE)
            gain = min(1, 27500 / max(map(abs, samples)))
            if role == 'death':
                gain *= .65
            pcm = array('h')
            for i, v in enumerate(samples):
                fade = min(1, i / (.012 * RATE), (end-i) / (tail * RATE))
                pcm.append(round(v * gain * (.5 - .5 * math.cos(math.pi * fade))))
            if sys.byteorder != 'little':
                pcm.byteswap()
            with wave.open(str(root / f'{role}{index}.wav'), 'wb') as f:
                f.setparams((1, 2, RATE, 0, 'NONE', 'not compressed'))
                f.writeframes(pcm.tobytes())
        print(role, len(specs.split()))
    (root / 'CREDITS.txt').write_text('Zombie Pack v1 by Cyber Apps — https://cyberofficial.itch.io/sfx-pack\n'
                                      'Edited, mixed and converted for openMERC Zombie Survive.\n', encoding='utf-8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path)
    parser.add_argument('base', type=Path)
    args = parser.parse_args()
    with ZipFile(args.archive) as archive:
        build(archive, args.base)
