#!/usr/bin/python3
"""Check four common infected with the common_floors.cfg setup on dm/nycctf1.
Enable common_voice, alert_ticks, series and shamble, om_botdebug 5,
s_disable 0 and s_om_debug 12. Use +set s_om_wavefile <fresh absolute path>.
For --shot fire from t10.9 to t11.5. Use god mode and run at least to t22.
For --no-pickup also set om_survival_common_no_pickup 1.
Optional survivor probe: at t18 move to 64 -560 164, then at t18.8,
t19.5 and t20.2 to x=-62,-126,-190 respectively with y=-172 z=32.
OMsnd cl timestamps refer to the client, CI_HEARD to server simulation time.
"""
import argparse
import re
from pathlib import Path


def check(path, shot, no_pickup):
    text = path.read_text(errors='replace')
    if ('ShutdownGame' not in text or 'writing the output to' not in text or 'godmode ON' not in text
            or 'ERROR:' in text or 'SZ_GetSpace: overflow' in text or 'SnapPosition' in text):
        raise ValueError('incomplete capture')
    first = text.partition('\nomsetpos 320.0 -704.0')[0]
    calls = re.findall(r'CI_HEARD ent (\d+) caller (\d+) target 1 t ([\d.]+)', first)
    if len(calls) != 3 or len({row[1:] for row in calls}) != 1 or ('CI_NOISE ' in first) != shot:
        raise ValueError('wrong wakeup or caller')
    caller = calls[0][1]
    pack = {caller} | {row[0] for row in calls}
    events = [(int(t), name, ent, channel) for t, name, ent, channel in re.findall(
        r'OMsnd: \[p=\d+ cl=(\d+)\] start (\S+) ent (\d+) ch (\d+)', first)]
    voices = [(t, name, ent) for t, name, ent, ch in events if ent in pack and ch == '2']
    screams = [(t, ent) for t, name, ent in voices if '/scream' in name]
    if len(pack) != 4 or len(screams) != 1 or screams[0][1] != caller:
        raise ValueError(f'wrong audible call {screams}')
    when = screams[0][0]
    dogs = [name for _, name, _, _ in events if 'dog/bark' in name or 'dog/bite' in name]
    idle = [(t, name) for t, name, _ in voices if t < when and '/choke' in name]
    grunts = [(t, name) for t, name, _ in voices if t > when and '/hit' in name]
    impacts = [ent for _, name, ent, ch in events if 'impact/player/hit' in name and ch == '1' and ent in pack]
    hits = re.findall(r'CI_HIT ent (\d+) target 1 ', first)
    print(path.parent.name, 'dogs', len(dogs), 'idle', idle, 'call', when,
          'grunts', len(grunts), 'impacts', len(impacts))
    if dogs or any(when - 300 <= t < when for t, _, _ in voices):
        raise ValueError('bark, bite or vocalization during freeze')
    if no_pickup and any(ent in pack and ch == '3' and name in ('weapons/gpistol/cock.wav', 'dm/armorpu.wav')
                         for _, name, ent, ch in events):
        raise ValueError('infected triggered a pickup')
    if no_pickup:
        skipped = re.findall(r'CI_SKIP_ITEM ent (\d+) t \S+ item (\d+) item_ctf_flag', first)
        flags = {item for ent, item in skipped if ent in pack}
        if not flags or any(ent in flags and name == 'dm/irespawn.wav' for _, name, ent, _ in events):
            raise ValueError('missed base flag or triggered a respawn')
        if 'omsetpos 64.0 -560.0' in first:
            if not flags.intersection(item for ent, item in skipped if ent == '1'):
                raise ValueError('survivor did not cross the same flag')
            if first.count('OMMINE took slot 1 ') != 2 or first.count('start weapons/gpistol/cock.wav ent 1 ch 3') != 3:
                raise ValueError('survivor did not take supplies')
    if sorted(impacts) != sorted(hits):
        raise ValueError(f'contact sounds per attacker do not match hits: {impacts} vs {hits}')
    if not shot and (len({name for _, name in idle}) < 2 or len({t for t, _ in idle}) != len(idle)):
        raise ValueError('missing or synchronized idle variants')
    if len({name for _, name in grunts}) < 2 or not impacts or min(t for t, _ in grunts) < when + 1000:
        raise ValueError('missing attack sounds or crowded shriek')
    if re.search(r'cut \(\w+\) [^ ]*/scream\d+\.wav', first) or not re.search(r'voice \d+: \S+/scream\d+\.wav .* gain 0\.[1-9]', first):
        raise ValueError('shriek cut or missing from mixer')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--shot', action='store_true')
    parser.add_argument('--no-pickup', action='store_true')
    parser.add_argument('logs', type=Path, nargs='+')
    args = parser.parse_args()
    failed = False
    for log in args.logs:
        try:
            check(log, args.shot, args.no_pickup)
        except ValueError as error:
            print(log, 'FAIL', error)
            failed = True
    raise SystemExit(int(failed))
