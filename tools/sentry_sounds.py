#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""sentry_sounds.py data/base [--mk2 | --heavy] — original bank, mk2 bank or heavy shot."""
import math
import random
import struct
import sys
import wave
from pathlib import Path

RATE = 22050


def sound(name, length, layers):
    # Layers: delay, duration, initial/final Hz, gain, noise, exponential damping.
    rng = random.Random(name)
    mix = [0.] * round(length * RATE)
    for delay, duration, start, end, gain, grit, decay in layers:
        phase = low = 0.
        for i in range(round(duration * RATE)):
            t = i / RATE
            u = t / duration
            phase += math.tau * (start + (end - start) * u) / RATE
            buzz = math.sin(phase) + .32 * math.sin(phase * 2.01) + .21 * math.sin(phase * 3.97)
            low += .55 * (rng.uniform(-1, 1) - low)
            env = min(1, t * 2000, (duration - t) * 160) * math.exp(-decay * u)
            mix[round(delay * RATE) + i] += env * (gain * buzz + grit * low)
    samples = [round(28500 * math.tanh(s)) for s in mix]
    with wave.open(str(folder / (name + '.wav')), 'wb') as out:
        out.setparams((1, 2, RATE, 0, 'NONE', 'not compressed'))
        out.writeframes(struct.pack(f'<{len(mix)}h', *samples))


class Cue:
    """Offline mono synthesis. All event offsets, lengths and ramps are in ms."""
    def __init__(self, name, length):
        self.name = 'mk2_' + name
        self.rng = random.Random(self.name)
        self.mix = [0.] * round(length * RATE / 1000)

    def layer(self, at, length, gain, source, decay=0, attack=1, release=6):
        first = round(at * RATE / 1000)
        n = min(len(self.mix) - first, round(length * RATE / 1000))
        for i in range(n):
            t = i / RATE
            env = min(1., t * 1000 / attack, (n - 1 - i) * 1000 / RATE / release)
            self.mix[first+i] += gain * env * math.exp(-decay*i/n) * source(t, i/n)

    def noise(self, at, length, hz, q, gain, decay, attack=0.3):
        # Constant-energy bandpass: tune the housing, rail friction and air separately.
        w = math.tau * hz / RATE
        a = math.sin(w) / (2*q)
        b = math.sqrt(3*a / (1+a))
        c, d = 2*math.cos(w)/(1+a), (a-1)/(1+a)
        x1 = x2 = y1 = y2 = 0.

        def band(t, u):
            nonlocal x1, x2, y1, y2
            x = self.rng.uniform(-1, 1)
            y1, y2 = b*(x - x2) + c*y1 + d*y2, y1
            x1, x2 = x, x1
            return y1

        self.layer(at, length, gain, band, decay, attack)

    def hit(self, at, hz, gain):
        # Hard contact followed by inharmonic modes of the receiver and its cover.
        self.noise(at, 16, 3360, .78, .74*gain, 5, .12)
        self.noise(at, 43, hz, 1.6, .62*gain, 4)
        for ratio, level, length in ((1, .68, 78), (2.71, .4, 52), (5.32, .29, 64), (8.8, .16, 35)):
            self.layer(at, length, gain*level, lambda t, u: math.sin(math.tau*hz*ratio*t), 4, .24)

    def drive(self, at, length, speed, gain):
        # Armature, reduction gears and brush chatter share one accelerating shaft.
        phase = 0.

        def motor(t, u):
            nonlocal phase
            rpm = (.38 + .62*(1-math.exp(-14*u))) * (1-.59*u**6)
            phase += math.tau*speed*rpm*(1 + .018*math.sin(93*t))/RATE
            teeth = 7*phase + .34*math.sin(phase)
            return (.43*math.sin(phase) + .23*math.sin(3*phase) + .36*math.sin(teeth)
                    + .16*math.sin(2*teeth) + .18*self.rng.uniform(-1, 1)*math.sin(teeth))

        self.layer(at, length, gain, motor, .4, 24, 42)
        self.noise(at, length, 385, 1.7, .29*gain, .55, 20)
        self.noise(at, length, 1760, 1.1, .18*gain, .9, 16)

    def pulse(self, at, length, hz, gain, alarm=False):
        def buzzer(t, u):
            phase = math.tau*hz*t + .48*(1-math.exp(-t*380))
            body = math.sin(phase) + .21*math.sin(2*phase) + .1*math.sin(3*phase)
            if alarm:
                body = math.tanh(2*body) * (.78 + .22*math.cos(math.tau*39*t))
            return body
        self.layer(at, length, gain, buzzer, .35, 4, 14)
        self.layer(at+21, length+30, gain*.14, buzzer, 2, 9, 24)

    def write(self, peak_db):
        # Remove DC after soft saturation; taper the last milliseconds even on rapid retriggers.
        dc = 0.
        for i, v in enumerate(self.mix):
            v = math.tanh(v)
            dc += .009*(v-dc)
            self.mix[i] = (v-dc)*min(1., (len(self.mix)-1-i)/(.009*RATE))
        scale = 32767 * 10**(peak_db/20) / max(map(abs, self.mix))
        samples = [round(x*scale) for x in self.mix]
        with wave.open(str(folder / (self.name + '.wav')), 'wb') as out:
            out.setparams((1, 2, RATE, 0, 'NONE', 'not compressed'))
            out.writeframes(struct.pack(f'<{len(samples)}h', *samples))


def heavy():
    # Wide initial crack, fast pressure drop and a lower, longer receiver thump.
    s = Cue('heavy', 278)
    s.name = 'heavy'
    s.noise(0, 13, 4720, .68, 1.55, 4, .09)
    s.noise(.2, 36, 1440, .72, 1.05, 3.7, .14)
    s.noise(.6, 76, 395, .92, 1.1, 3.2)
    s.layer(.2, 102, 1.6, lambda t, u: math.sin(math.tau*(62*t + .94*(1-math.exp(-148*t)))), 3.6, .36)
    s.noise(2, 112, 113, 1.15, .88, 3.8, 2)
    # Bolt hits and a short, diffuse return. Keep the tail below the next shot.
    s.hit(23, 377, .46)
    s.noise(28, 37, 1820, 1.4, .16, 1.2, 4)
    s.hit(65, 253, .59)
    s.hit(71, 689, .21)
    for at, hz, gain in ((9, 720, .39), (19, 280, .32), (43, 970, .13), (73, 340, .1)):
        s.noise(at, 278-at, hz, .78, gain, 6, 1.4)
    s.write(-2.4)


def mk2():
    # One weapon channel: fit the blast, reflections and both bolt stops inside 100 ms.
    s = Cue('fire', 99)
    s.noise(0, 16, 3940, .65, 1.22, 4, .12)
    s.noise(.4, 44, 935, .83, .94, 4)
    s.noise(1, 82, 205, 1.05, .89, 3.8)
    s.layer(0, 75, 1.24, lambda t, u: math.sin(math.tau*(82*t + .84*(1-math.exp(-182*t)))), 3)
    for at, gain in ((8, .43), (17, .31), (32, .17)):
        s.noise(at, 66, 510, .74, gain, 3.8)
    s.hit(29, 487, .54)
    s.noise(37, 30, 2130, 1.2, .105, .65, 5)
    s.hit(64, 341, .72)
    s.hit(71, 733, .2)
    s.write(-2.4)

    s = Cue('lock', 485)
    s.hit(0, 296, .53)
    s.drive(6, 219, 115, .31)
    s.pulse(44, 87, 1180, .54)
    s.pulse(193, 125, 1575, .58)
    s.hit(333, 393, .49)
    s.hit(354, 217, .38)
    s.noise(353, 132, 251, 2, .13, 4)
    s.write(-5)

    # Empty can start on the very same tick as the last shot.
    s = Cue('empty', 791)
    s.hit(80, 589, .5)
    s.hit(111, 355, .4)
    for at, hz in ((148, 804), (335, 675), (522, 536)):
        s.pulse(at, 138 if at < 522 else 210, hz, .65, alarm=True)
    s.write(-5.5)

    s = Cue('load', 697)
    s.hit(0, 562, .58)
    s.noise(14, 140, 1210, 1.3, .19, 1, 28)
    s.hit(116, 245, .62)
    s.noise(216, 128, 583, 1.5, .26, .55, 47)
    s.hit(325, 163, 1.06)
    s.hit(349, 674, .51)
    s.noise(429, 108, 1670, 1.2, .2, .75, 15)
    for i in range(6):
        s.hit(439+12*i, 465+19*i, .16)
    s.hit(544, 314, .96)
    s.hit(557, 517, .48)
    s.noise(555, 142, 212, 2, .15, 4)
    s.write(-3.5)

    s = Cue('deploy', 852)
    s.noise(0, 221, 107, 1.6, 1.13, 5)
    s.hit(0, 149, 1.14)
    s.hit(31, 273, .65)
    s.drive(102, 486, 93, .48)
    s.noise(136, 435, 1340, .85, .14, 1.75, 30)
    for at, hz in ((289, 441), (378, 382), (451, 267), (533, 184), (619, 293)):
        s.hit(at, hz, .36 if at < 500 else .88)
    s.noise(620, 232, 145, 1.9, .44, 5)
    s.hit(655, 530, .39)
    s.write(-3.5)

    s = Cue('servo', 450)
    s.hit(0, 281, .31)
    s.drive(5, 353, 128, .56)
    s.hit(344, 205, .32)
    s.noise(347, 103, 323, 2, .14, 4)
    s.write(-10)


if __name__ == '__main__':
    if len(sys.argv) not in (2, 3) or (len(sys.argv) == 3 and sys.argv[2] not in ('--mk2', '--heavy')):
        sys.exit(__doc__)
    folder = Path(sys.argv[1]) / 'sound' / 'sentry'
    if len(sys.argv) == 3:
        folder.mkdir(parents=True, exist_ok=True)
        if sys.argv[2] == '--heavy':
            heavy()
        else:
            mk2()
        sys.exit(0)
    folder.mkdir(parents=True, exist_ok=False)
    sound('fire', .099, [(0, .017, 1550, 520, .74, 4.8, 3), (0, .095, 152, 49, 1.5, 1.3, 3),
                         (.003, .075, 840, 230, .78, .52, 2), (.057, .038, 387, 240, .6, 1.45, 4)])
    sound('lock', .17, [(0, .046, 1250, 1620, .58, 0, .6), (.062, .102, 2190, 2110, .55, 0, 2)])
    sound('empty', .81, [(i * .26, .213, 795, 390, .73, .04, .6) for i in range(3)])
    sound('load', .45, [(0, .15, 243, 85, .7, 1.9, 5), (.12, .15, 890, 350, .22, .84, 2),
                         (.24, .1, 380, 132, .89, 2, 5), (.315, .12, 1070, 1110, .35, 0, 3)])
    sound('deploy', .57, [(0, .26, 135, 50, .93, 2.1, 6), (.08, .31, 106, 515, .27, .19, .7),
                           (.365, .15, 370, 130, .59, 1.6, 5), (.42, .14, 630, 633, .39, 0, 3)])
