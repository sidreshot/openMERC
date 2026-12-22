#!/usr/bin/python3
"""Compare two nycctf1 listen logs (om_botdebug 5, s_om_debug 12, OpenAL wave).
Use common_stagger.cfg with s_disable 0, common_vocals 1, common_answers 1,
no t14.7 move, quit t23. For --hurt aim 166/23 and fire t14.15 to t20;
for --shot fire t10.95 to t11.55. For --contact omit heretic and fire.
For --steps follow common_steps.py inside, comparing identical CI_STEP input.
For --horde use common_horde.cfg with voice, vocals, answers and windup on.
Set om_survival_common_reactions 1 before the map in the second run only.
"""
import argparse
import re
import wave
from array import array
from pathlib import Path


def bank(base):
    root = base / 'sound/infected/react'
    unique = set()
    for kind in 'idle cry rush strike death swipe pain answer alarm flesh'.split():
        lengths = []
        for n in range(1, 13):
            path = root / f'{kind}{n}.wav'
            assert path.is_file(), path
            with wave.open(str(path)) as f:
                assert f.getparams()[:3] == (1, 2, 22050), path
                data = f.readframes(f.getnframes())
            samples = array('h', data)
            assert data not in unique and not samples[0] and not samples[-1], path
            assert 0 < max(map(abs, samples)) <= 28000, path
            unique.add(data)
            lengths.append(len(samples) / 22050)
        assert min(lengths) >= .12 and max(lengths) <= (1.5 if kind in ('alarm', 'cry') else 2), kind
        print(kind, len(lengths), round(min(lengths), 3), round(max(lengths), 3))


def check(before, after, mode):
    a, b = (p.read_text(errors='replace') for p in (before, after))
    for s in (a, b):
        assert 'ShutdownGame' in s and 'Wave File Writer' in s
        assert not re.search(r'ERROR:|overflow|SnapPosition|couldn.t load sound/infected', s, re.I)
    pattern = r'^(?:CI_(?:STATE|HOLD|HEARD|NOISE|POS|HURT|WIND|MISS|HIT|RALLY)|OMBULLET player) .*'
    trace = re.findall(pattern, a, re.M)
    assert trace and trace == re.findall(pattern, b, re.M), 'gameplay changed'
    starts = r'start (\S+) ent (\d+) ch ([24]) vol \d+ .*? at (.*?), listener'
    events = re.findall(starts, b)
    if mode == 'fallback':
        assert events and events == re.findall(starts, a) and 'start infected/react/' not in b
        return
    assert 'start infected/react/' in b, 'reaction bank not played'
    actors = dict(re.findall(r'CI_TIMBRE ent (\d+) voice (\d+)', b))
    assert len(actors) >= 2
    if mode == 'horde':
        assert len(actors) == 50 and 'living 50' in b
        # Pmove uses CHAN_VOICE for movement; it must match the control.
        def jumps(text):
            return [e for e in re.findall(starts, text) if e[0] == 'player/jump.wav']
        assert jumps(b) == jumps(a)
        assert 'cut (override) infected/react/' not in b
    roles = []
    for path, ent, channel, pos in events:
        if ent not in actors:
            continue
        if mode == 'horde' and path == 'player/jump.wav':
            continue
        if channel == '2':
            assert path.startswith('infected/react/'), (path, ent)
        m = re.fullmatch(r'infected/react/([a-z]+)(\d+)\.wav', path)
        if not m:
            continue
        kind = m[1]
        assert (kind == 'flesh') == (channel == '4')
        assert (int(m[2])-1)//4 == (int(actors[ent])-1)//4, (ent, path)
        assert kind != 'death' or pos != '(entity)'
        assert re.search(r'voice \d+: ' + re.escape(path) + r' .*gain (?!0\.000)\d', b), path
        roles.append((kind, ent))
    assert any(k == ('rush' if mode == 'horde' else 'idle') for k, e in roles)
    if mode in ('shot', 'steps'):
        noise, volume = ('1', '255') if mode == 'shot' else ('2', '183')
        assert re.search(rf'CI_NOISE ent \d+ kind {noise} ', b)
        assert re.search(rf'start infected/react/alarm\d+.wav ent \d+ ch 2 vol {volume} ', b)
    else:
        assert any(k == 'cry' for k, e in roles)
    assert not re.search(r'cut \(override\) infected/react/(?:strike|swipe)\d+\.wav', b) or mode == 'hurt', 'cut effort'
    if mode == 'hurt':
        injured = re.findall(r'CI_HURT ent (\d+) ', b)
        hp = re.findall(r'OMBULLET player .*? hp (\d+)->(-?\d+)', b)
        assert len(hp) == len(injured)
        pain = [e for k, e in roles if k == 'pain']
        assert pain and set(pain) <= {e for e, (old, new) in zip(injured, hp) if 0 < int(new) < int(old)}
        assert [e for k, e in roles if k == 'death'] == [e for e, (_, new) in zip(injured, hp) if int(new) <= 0]
    hits = re.findall(r'CI_HIT ent (\d+) .* damage [1-9]\d*', b)
    assert [e for k, e in roles if k == 'flesh'] == hits
    if mode == 'contact':
        assert hits
    print(after.parent.name, len(trace), 'matched events;', len(roles), 'sounds', sorted({k for k, _ in roles}))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bank', type=Path)
    choice = parser.add_mutually_exclusive_group()
    for mode in ['hurt', 'shot', 'steps', 'contact', 'horde', 'fallback']:
        choice.add_argument('--' + mode, action='store_const', dest='mode', const=mode)
    parser.add_argument('logs', type=Path, nargs='*')
    args = parser.parse_args()
    if args.bank:
        bank(args.bank)
    if args.logs:
        check(*args.logs, args.mode)
    elif not args.bank:
        parser.error('provide --bank or two logs')
