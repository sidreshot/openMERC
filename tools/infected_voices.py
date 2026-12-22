#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Synthesize original common-infected calls into a fresh staging base.

No samples or third-party packages. Pass the staging base, not its sound/
directory. Use --pack to add the optional per-life voices in a separate
subdirectory. Use tools/mkpak.py on the result or place it in a test -basedir.
"""
import argparse
import math
import random
import struct
import wave
from pathlib import Path

RATE = 22050
# Seconds, then control points (relative time, glottal Hz, mouth opening,
# intensity, breath). The second catch in a breath is intentionally uneven.
GESTURES = {
    'idle': (1.54, [(0, 73, .14, 0, .8), (.19, 89, .27, .43, .44), (.3, 76, .2, .13, .8),
                    (.44, 98, .35, .82, .17), (.69, 67, .21, .61, .27), (.82, 60, .12, .23, .6),
                    (.88, 71, .17, .32, .68), (1, 55, .1, 0, 1)]),
    'cry': (1.31, [(0, 119, .22, 0, .8), (.055, 174, .66, .84, .25), (.17, 316, .98, 1, .09),
                   (.36, 282, .87, .92, .16), (.44, 225, .77, .61, .31), (.5, 304, 1, .97, .12),
                   (.68, 236, .79, .85, .21), (.86, 103, .4, .46, .4), (1, 68, .16, 0, .93)]),
    'rush': (.68, [(0, 107, .2, 0, 1), (.13, 144, .48, .68, .31), (.37, 89, .28, .24, .68),
                   (.48, 112, .32, .09, .94), (.62, 157, .59, 1, .24), (.83, 91, .35, .58, .4),
                   (1, 66, .19, 0, .93)]),
    'strike': (.34, [(0, 110, .32, 0, .75), (.13, 212, .9, 1, .13), (.24, 174, .79, .96, .15),
                     (.57, 92, .56, .68, .22), (.72, 74, .27, .27, .62), (1, 66, .16, 0, 1)]),
    'death': (1.08, [(0, 158, .47, 0, .4), (.09, 149, .77, 1, .19), (.29, 81, .43, .7, .25),
                     (.48, 61, .26, .27, .57), (.57, 75, .32, .38, .32), (.71, 52, .2, .16, .78),
                     (1, 47, .11, 0, 1)]),
}


# Register, tract scale, time scale, aspiration, false-fold period and call.
# Keep the same throat across all gestures, not the same envelope at 12 speeds.
PACK = (
    (.69, .83, 1.09, .88, 2, 'bark'), (.82, .92, .89, 1.18, 3, 'break'),
    (1.24, 1.10, .97, .76, 4, 'peal'), (.91, .88, 1.12, 1.32, 2, 'break'),
    (1.13, 1.03, .84, 1.23, 3, 'bark'), (1.42, 1.16, .93, .89, 2, 'peal'),
    (.74, .95, 1.04, 1.35, 4, 'peal'), (1.04, .97, 1.01, .81, 2, 'break'),
    (1.32, 1.07, .87, 1.08, 3, 'break'), (.86, .86, .96, .78, 4, 'bark'),
    (1.16, 1.12, 1.06, 1.18, 2, 'peal'), (.98, 1.04, .91, .94, 3, 'bark'),
)
CALLS = {
    'bark': (1.02, [(0, 108, .27, 0, .68), (.04, 244, .91, 1, .16), (.19, 133, .63, .65, .31),
                    (.25, 91, .26, .14, .87), (.32, 270, 1, 1, .1), (.47, 305, .89, .93, .12),
                    (.74, 157, .69, .72, .23), (1, 57, .19, 0, .9)]),
    'break': GESTURES['cry'],
    'peal': (1.33, [(0, 122, .19, 0, .9), (.07, 149, .42, .7, .36), (.20, 317, .96, 1, .1),
                    (.49, 353, .74, .89, .15), (.61, 310, .92, 1, .09), (.68, 132, .83, .47, .31),
                    (.74, 188, .81, .72, .21), (1, 62, .17, 0, .97)]),
}
SWIPE = (.41, [(0, 89, .21, 0, .79), (.1, 110, .36, .4, .62), (.31, 191, .84, 1, .13),
               (.42, 154, .68, .87, .21), (.56, 101, .48, .26, .61), (.68, 118, .42, .53, .48),
               (1, 61, .16, 0, .98)])


class Resonator:
    """Two-pole vocal tract resonance, with continuously moving centre."""
    def __init__(self, width):
        self.radius = math.exp(-math.pi * width / RATE)
        self.y1 = self.y2 = 0.0

    def sample(self, x, hz):
        r = self.radius
        y = (1 - r) * x + 2 * r * math.cos(math.tau * hz / RATE) * self.y1 - r*r * self.y2
        self.y2, self.y1 = self.y1, y
        return y


def synth(kind, voice, pack=False):
    rng = random.Random(f'{kind}{voice}')
    if pack:
        pitch, size, tempo, air_scale, period, call = PACK[voice - 1]
        duration, points = CALLS[call] if kind == 'cry' else SWIPE if kind == 'swipe' else GESTURES[kind]
        # Shift individual catches, stress and vowel shape. Keep end points at silence.
        points = [points[0]] + [
            (t + rng.uniform(-.016, .016), hz * rng.uniform(.85, 1.14), mouth * rng.uniform(.86, 1.09),
             amp * rng.uniform(.76, 1.12), min(.96, air * air_scale))
            for t, hz, mouth, amp, air in points[1:-1]] + [points[-1]]
    else:
        duration, points = GESTURES[kind]
        pitch, size, tempo = ((.82, .88, 1.07), (1.03, 1, 1), (1.29, 1.12, .89))[voice - 1]
        period = 3
    count = round(duration * tempo * RATE)
    tract = [Resonator(w) for w in (135, 195, 270, 390)]
    phase = last = jitter = rasp = breath = 0.0
    cycle = k = 0
    samples = []
    for i in range(count):
        t = i / (count - 1)
        while t > points[k + 1][0]:
            k += 1
        a, b = points[k:k + 2]
        f = (t - a[0]) / (b[0] - a[0])
        hz, mouth, amp, air = (u + f * (v - u) for u, v in zip(a[1:], b[1:]))
        # Cycle jitter and intermittent false-fold closure break up periodicity.
        phase += hz * pitch * (1 + jitter + .027 * math.sin(47 * t + voice)) / RATE
        if phase >= 1:
            cycle += 1
            phase -= 1
            jitter = rng.uniform(-.115, .115)
            rasp = rng.uniform(.36, .74) if cycle % period else rng.uniform(.85, 1.2)
        if phase < .38:
            flow = .5 - .5 * math.cos(math.pi * phase / .38)
        elif phase < .55:
            flow = math.cos(math.pi * (phase - .38) / .34)
        else:
            flow = 0
        pulse = (flow - last) * RATE / (hz * pitch * 7)
        last = flow
        noise = rng.uniform(-1, 1)
        breath += .64 * (noise - breath)
        source = pulse * rasp * (1 - air) + breath * (.12 + .92 * air + .32 * flow)
        freqs = (295 + mouth * 530, 870 + mouth * 590, 2200 + mouth * 355, 3550 - mouth * 320)
        y = sum(band.sample(source, hz * size) * gain
                for band, hz, gain in zip(tract, freqs, (.64, .89, .73, .44)))
        samples.append(amp * math.tanh(2.2 * y + .1 * noise * air))
    # Death bypasses the chorus limiter; several point-blank voices can stack.
    peak = 11500 if pack and kind == 'death' else 27500
    scale = peak / max(map(abs, samples))
    return struct.pack(f'<{count}h', *(round(s * scale) for s in samples))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', type=Path)
    parser.add_argument('--pack', action='store_true', help='write only the expanded bank')
    args = parser.parse_args()
    folder = args.base / 'sound' / 'infected'
    if args.pack:
        folder /= 'pack'
    folder.mkdir(parents=True, exist_ok=False)
    for kind in list(GESTURES) + (['swipe'] if args.pack else []):
        for voice in range(1, 1 + (len(PACK) if args.pack else 3)):
            with wave.open(str(folder / f'{kind}{voice}.wav'), 'wb') as wav:
                wav.setparams((1, 2, RATE, 0, 'NONE', 'not compressed'))
                wav.writeframes(synth(kind, voice, args.pack))
