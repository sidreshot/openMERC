#!/usr/bin/python3
"""Validate an optional generated voice bank and OMsnd starts in common_preview.py.
Pass the base directory followed by the menu, breakaway and wave-clear logs.
Use --stock for the same fixtures with the bank missing or disabled.
"""
import argparse
import math
import re
import struct
import wave
from pathlib import Path


def bank(base):
    unique = set()
    for kind in ('idle', 'cry', 'rush', 'strike', 'death'):
        for variant in range(1, 4):
            path = base / 'sound' / 'infected' / f'{kind}{variant}.wav'
            if not path.is_file():
                raise ValueError(f'missing {path}')
            with wave.open(str(path), 'rb') as wav:
                if (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) != (1, 2, 22050):
                    raise ValueError(f'not mono PCM16/22050: {path}')
                n = wav.getnframes()
                data = wav.readframes(n)
            samples = struct.unpack(f'<{n}h', data)
            rms = math.sqrt(sum(x*x for x in samples) / n)
            if not 0.18 <= n / 22050 <= 1.9 or not 1200 < rms < 13000 or max(map(abs, samples)) >= 32000:
                raise ValueError(f'bad levels/duration: {path} {rms} {n}')
            if samples[0] or samples[-1] or data in unique:
                raise ValueError(f'click or duplicate: {path}')
            unique.add(data)
            print(path.name, n, 'rms', round(rms), 'peak', max(map(abs, samples)))


def check(path, stock):
    s = path.read_text(errors='replace')
    if 'ShutdownGame' not in s or 'writing the output to' not in s or re.search(
            r'ERROR:|overflow|[Cc]ouldn.t load sound/infected|start enemy/dog/', s):
        raise ValueError(f'incomplete or broken audio: {path}')
    starts = re.findall(r'OMsnd: .*? start (\S+) ent (\d+) ch 2 vol (\d+) .*? at (.*?), listener', s)
    calls = re.findall(r'CI_HEARD ent (\d+) caller (\d+) target 1 ', s)
    if not calls:
        raise ValueError(f'pack did not wake: {path}')
    caller = calls[0][1]
    pack = {e for pair in calls for e in pair}
    voices = [(name, e, pos) for name, e, _, pos in starts if e in pack and name.startswith('infected/')]
    if stock:
        if voices or not any('/scream' in name and e == caller for name, e, *_ in starts):
            raise ValueError(f'wrong fallback: {path}')
        return set()
    kinds = set()
    for name, e, pos in voices:
        match = re.fullmatch(r'infected/(idle|cry|rush|strike|death)([123])\.wav', name)
        if not match or int(match[2]) != int(e) % 3 + 1:
            raise ValueError(f'wrong voice for {e}: {name}')
        kinds.add(match[1])
        if match[1] == 'death' and pos == '(entity)':
            raise ValueError('death not positioned')
        if not re.search(r'voice \d+: ' + re.escape(name) + r' .*gain (?!0\.000)\d', s):
            raise ValueError(f'no positive gain for {name}')
    if [e for name, e, _ in voices if '/cry' in name] != [caller]:
        raise ValueError(f'wrong caller: {path}')
    if re.search(r'cut .*infected/cry', s) and not any(
            '/death' in name and e == caller for name, e, _ in voices):
        raise ValueError(f'shriek cut while caller alive: {path}')
    # These fixtures put the whole pack within hearing range. Compare at
    # client time, allowing a frame of jitter in the 1.5 s quiet window.
    events = re.findall(r'cl=(\d+)\] start infected/(cry|rush|strike|death)\d\.wav ent (\d+)', s)
    cry = next(int(t) for t, kind, e in events if kind == 'cry' and e == caller)
    # Normalize the client/server clock offset at the horde call. Allow
    # a single server tick of packet timing jitter, never an entire swing.
    heard = re.search(r'CI_HEARD ent \d+ caller \d+ target 1 t (\S+)', s)
    if not heard:
        raise ValueError(f'missing call timestamp: {path}')
    offset = round(float(heard[1]) * 1000) - cry
    winds = [(e, round(float(t) * 1000)) for e, t in re.findall(
        r'CI_WIND ent (\d+) target 1 t (\S+)', s)]
    for t, kind, e in events:
        if kind == 'strike' and not any(e == bot and abs(int(t) + offset - ms) <= 100 for bot, ms in winds):
            raise ValueError(f'effort without corresponding windup: ent {e} cl={t} {path}')
    for t, kind, e in events:
        if kind == 'death' and e == caller:
            break
        if kind in ('rush', 'strike') and e in pack and 0 <= int(t) - cry < 1400:
            raise ValueError(f'{kind} crowds shriek at +{int(t) - cry} ms: {path}')
    print(path.parent.name, len(voices), sorted(kinds))
    return kinds


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stock', action='store_true')
    parser.add_argument('base', type=Path)
    parser.add_argument('logs', nargs='*', type=Path)
    args = parser.parse_args()
    try:
        if not args.stock:
            bank(args.base)
        found = set().union(*(check(p, args.stock) for p in args.logs))
        if args.logs and not args.stock and len(found) != 5:
            raise ValueError(f'incomplete coverage: {found}')
    except ValueError as error:
        raise SystemExit(str(error))
