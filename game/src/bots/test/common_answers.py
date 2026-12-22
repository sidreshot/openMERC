#!/usr/bin/python3
"""Compare a pack-voice sight run with and without common_answers.
Use common_pack_voices.py's sight scene, om_botdebug 6 and s_om_debug 12.
Move to 24 -544 25 0 0 at t22, clear at t45. Compare identical fixedtime.
"""
import argparse
import re
import wave
from array import array
from pathlib import Path


def check(control, run):
    before, text = (p.read_text(errors='replace') for p in (control, run))
    events = r'^CI_(?:LIVE|HEARD|HOLD|RALLY|STATE|POS|WIND|HIT) .*'
    for s in (before, text):
        assert 'ShutdownGame' in s and 'Wave File Writer' in s
        assert not re.search(r'ERROR:|overflow|cut .*infected/pack/cry', s, re.I)
    assert re.findall(events, text, re.M) == re.findall(events, before, re.M), 'AI changed'
    heard = re.findall(r'CI_HEARD ent (\d+) caller (\d+) target 1 t (\S+)', text)
    assert len(heard) == 2 and len({(c, t) for _, c, t in heard}) == 1, heard
    caller = heard[0][1]
    voice = {}
    for ent, timbre in re.findall(r'CI_TIMBRE ent (\d+) voice (\d+)', text):
        voice.setdefault(ent, timbre)
    starts = re.findall(r'cl=(\d+)\] start infected/pack/([a-z]+)(\d+)\.wav ent (\d+) ch 2 ', text)
    calls = [int(t) for t, kind, v, ent in starts if kind == 'cry' and ent == caller]
    assert len(calls) == 1, calls
    answers = [(int(t) - calls[0], v, ent) for t, kind, v, ent in starts
               if kind == 'rush' and 0 < int(t) - calls[0] < 1500]
    print(run.parent.name, 'caller', caller, 'replies (ms, voice, entity)', answers)
    assert len(answers) == 2, 'expected two early, staggered pursuit replies'
    assert {e for _, _, e in answers} == {e for e, _, _ in heard}
    assert len({voice[caller], *(v for _, v, _ in answers)}) == 3
    assert 400 <= answers[0][0] <= 800 and 950 <= answers[1][0] <= 1300
    for delay, v, ent in answers:
        assert v == voice[ent]
        assert not any(e == ent and 0 < int(t) - calls[0] - delay < 770 for t, _, _, e in starts)
        assert not any(e == ent and kind == 'rush' and delay < int(t) - calls[0] < 3900
                       for t, kind, _, e in starts), 'first mood repeated an answer'
        assert f'CI_HIT ent {ent} target 1 ' in text
    assert any(kind == 'death' for _, kind, _, _ in starts)
    with wave.open(str(run.with_name('audio.wav')), 'rb') as w:
        assert w.getparams()[:3] == (2, 2, 48000)
        peak = max(map(abs, array('h', w.readframes(w.getnframes()))))
        assert 1000 < peak < 32767, peak
    print('peak', peak, 'matched events', len(re.findall(events, text, re.M)))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('control', type=Path)
    parser.add_argument('runs', type=Path, nargs='+')
    args = parser.parse_args()
    for run in args.runs:
        check(args.control, run)
