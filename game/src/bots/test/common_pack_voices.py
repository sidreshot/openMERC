#!/usr/bin/python3
"""Check the optional pack bank or compare two om_botdebug 6 / s_om_debug 12 logs.
Use the same sight fixture with pack_voices disabled/enabled before map load.
For a repeated wave-clear fixture use --waves; for absent pack data use --fallback.
"""
import argparse
from array import array
from collections import defaultdict
import re
import struct
import wave
from pathlib import Path


def bank(base):
    data = set()
    for kind in ('idle', 'cry', 'rush', 'strike', 'death', 'swipe'):
        lengths = set()
        for n in range(1, 13):
            path = base / 'sound' / 'infected' / 'pack' / f'{kind}{n}.wav'
            with wave.open(str(path), 'rb') as w:
                assert w.getparams()[:3] == (1, 2, 22050), path
                frames = w.getnframes()
                raw = w.readframes(frames)
            assert raw not in data and .18 < frames / 22050 < (1.5 if kind == 'cry' else 1.9), path
            data.add(raw)
            lengths.add(frames)
            samples = struct.unpack(f'<{frames}h', raw)
            rms = (sum(x*x for x in samples) / frames) ** .5
            assert not samples[0] and not samples[-1] and max(map(abs, samples)) < 32000, path
            if kind == 'death':
                assert max(map(abs, samples)) <= 12000, f'no close-range mix headroom: {path}'
            assert 1200 < rms < 13000, (path, rms)
        assert len(lengths) >= 8, kind
        print(kind, len(lengths), 'durations (ms)', round(min(lengths)/22.05), round(max(lengths)/22.05))


def compare(old, new, waves, fallback):
    a, b = (p.read_text(errors='replace') for p in (old, new))
    for s in (a, b):
        assert 'ShutdownGame' in s and 'Wave File Writer' in s
        assert not re.search(r'ERROR:|overflow|couldn.t load sound/infected|start enemy/dog/', s, re.I)
    events = r'^CI_(?:LIVE|STATE|HOLD|HEARD|POS|WIND|HIT) .*'
    control, current = (re.findall(events, s, re.M) for s in (a, b))
    assert control and control == current, 'simulation changed'
    starts = r'start infected/(\w+)/(\w+?)(\d+)\.wav ent (\d+) ch 2 '
    legacy = r'start infected/(\w+\d+)\.wav ent (\d+) ch 2 '
    assert re.search(legacy, a) and not re.search(starts, a)
    if fallback:
        assert not re.search(starts, b) and re.findall(legacy, a) == re.findall(legacy, b)
        print('legacy calls preserved', len(re.findall(legacy, b)))
        return
    assert re.search(starts, b) and not re.search(legacy, b), 'missing or mixed pack bank'
    # OpenAL Soft wave writer, stereo PCM16. Death may override a swing,
    # but not remove other positioned breaths or saturate the close mix.
    deaths = r'death\d+\.wav ent (\d+) ch 2 vol '
    assert re.findall(deaths, a) == re.findall(deaths, b)
    with wave.open(str(new.with_name('audio.wav')), 'rb') as w:
        assert w.getparams()[:3] == (2, 2, 48000)
        samples = array('h', w.readframes(w.getnframes()))
        assert 1000 < max(map(abs, samples)) < 32767, 'silent or saturated output'
    if waves:
        volumes = re.findall(deaths + r'(\d+)', b)
        assert any(0 < int(v) < 255 for _, v in volumes), 'no chorus attenuation'
    live, strikes = {}, {}
    history = defaultdict(list)
    kinds, full_pack = set(), False
    for line in b.splitlines():
        assigned = re.match(r'CI_TIMBRE ent (\d+) voice (\d+)', line)
        if assigned:
            ent, voice = assigned.groups()
            live[ent] = voice
            history[ent].append(voice)
            strikes.pop(ent, None)
        census = re.match(r'CI_LIVE .* living (\d+)', line)
        if census:
            count = int(census[1])
            if count and count == len(live):
                assert len(set(live.values())) == min(count, 12), live
                full_pack |= count == 12
            if not count:
                live.clear()
        start = re.search(starts, line)
        if not start:
            continue
        folder, kind, voice, ent = start.groups()
        assert folder == 'pack' and history[ent][-1] == voice, line
        if kind in ('strike', 'swipe'):
            assert strikes.get(ent) != kind, line
            strikes[ent] = kind
        kinds.add(kind)
    if waves:
        assert full_pack, 'no observed wave of twelve distinct voices'
        assert any(len(set(v)) > 1 for v in history.values())
    else:
        assert {'cry', 'strike', 'swipe', 'idle', 'death'} <= kinds, kinds
        assert 'CI_HEARD ' in b and 'CI_HIT ' in b
        assert not re.search('cut .*infected/pack/cry', b)
    print(new.parent.name, len(current), 'matched events, voices', dict(history), sorted(kinds))


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--bank', type=Path)
    ap.add_argument('--waves', action='store_true')
    ap.add_argument('--fallback', action='store_true')
    ap.add_argument('logs', nargs='*', type=Path)
    args = ap.parse_args()
    if args.bank:
        bank(args.bank)
    if args.logs:
        compare(*args.logs, args.waves, args.fallback)
    elif not args.bank:
        ap.error('provide --bank or a pair of logs')
