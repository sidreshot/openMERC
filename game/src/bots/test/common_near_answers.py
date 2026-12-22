#!/usr/bin/python3
"""Defense profile (nycctf1), wave pause 3, protected survivor upstairs.
Clear at t15 and t23, quit at t55. Record OpenAL stereo 48 kHz with volume
0.65, s_om_debug 13 and om_botdebug 6. Compare controls at equal fixedtime.
"""
import re
import sys
import wave
from array import array
from pathlib import Path


def check(path):
    text = path.read_text(errors='replace')
    assert 'ShutdownGame' in text and 'Wave File Writer' in text
    assert not re.search(r'ERROR:|overflow|ran dry|cut .*infected/pack/cry', text, re.I)
    battle = text.partition('Zombie Survive: wave 3 started, size 12')[2]
    heard = re.findall(r'^CI_HEARD ent (\d+) caller (\d+) target 1 t (\S+)', battle, re.M)
    assert len({e for e, _, _ in heard}) == 11 and len({(c, t) for _, c, t in heard}) == 1
    caller = heard[0][1]
    replies = re.findall(r'^CI_ANSWER ent (\d+) t \S+ voice (\d+)', battle, re.M)
    assert len(replies) == 2 and len({e for e, _ in replies}) == 2, replies
    starts = re.findall(r'\[p=(\d+) cl=(\d+)\] start infected/pack/(cry|rush)(\d+)\.wav ent (\d+) ch 2 ', battle)
    cries = [(int(t), v) for _, t, kind, v, e in starts if kind == 'cry' and e == caller]
    assert len(cries) == 1 and len({cries[0][1], *(v for _, v in replies)}) == 3
    for (ent, voice), (lo, hi) in zip(replies, [(400, 800), (950, 1300)]):
        assert any(e == ent for e, _, _ in heard)
        launches = [(p, int(t)-cries[0][0]) for p, t, k, v, e in starts
                    if k == 'rush' and (e, v) == (ent, voice) and 0 < int(t)-cries[0][0] < 1500]
        assert len(launches) == 1, launches
        (clock, delay), = launches
        gain = re.search(rf'\[p={clock}\] voice \d+: infected/pack/rush{voice}\.wav vol \d+ 3d gain (\S+)', battle)
        assert gain and lo <= delay <= hi, launches
        print(path.parent.name, 'reply', ent, 'voice', voice, 'ms', delay, 'gain', gain[1])
        assert float(gain[1]) >= .25, 'distant reply despite nearby recruits'
    with wave.open(str(path.with_name('audio.wav')), 'rb') as stream:
        assert stream.getparams()[:3] == (2, 2, 48000)
        peak = max(map(abs, array('h', stream.readframes(stream.getnframes()))))
        assert 1000 < peak < 32767, peak
        print('peak', peak)


if __name__ == '__main__':
    for log in sys.argv[1:]:
        check(Path(log))
