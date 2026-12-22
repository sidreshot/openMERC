#!/usr/bin/python3
"""Fresh common_floors.cfg, om_survival_common_corpse/mobile/feet/series 1,
wave_pause 90, om_botdebug 5, developer 1, fixedtime 100000. Keep heretic;
remove both survivor moves. At t15.5 set om_survival_test_clear_zombies 1,
or instead set om_shotdebug 1 and schedule t10.8 "cmd omsetpos 168 -96 24
174 20", t14.1 "+attack", t20 "-attack". With refresh on, set om_entdump 1
at t14.3..20.9 every 100 ms, then t25,35,49. Quit t51. Check pixels too.
"""
import re
import sys
from pathlib import Path


def check(path):
    text = Path(path).read_text(errors='replace')
    if 'ShutdownGame' not in text or re.search('ERROR:|SnapPosition|Segmentation fault', text):
        return False
    slots = set(re.findall(r'Zombie Survive: corpse slot (\d+)', text))
    kills = len(re.findall(r'OMBULLET player .* hp [1-9]\d*->(?:0|-\d+) mesh', text))
    cleared = 'test cleared wave 1' in text
    if len(slots) != (4 if cleared else 2) or (not cleared and kills != len(slots)):
        print(path, 'wrong death scenario', slots)
        return False
    frames = []
    transferred = set()
    for block in text.split('om_entdump: real ')[1:]:
        stamp = re.search(r'game time ([\d.]+)', block)
        if not stamp:
            return False
        time = float(stamp[1])
        models = {ent: (handle, xyz) for ent, xyz, handle, flags in re.findall(
            r'  ent (\d+) org\(([^)]+)\) ang\([^)]+\) frame (\d+) flags (\w+) alpha 1\b', block)
                  if int(flags, 16) & 0x400000 and int(handle)}
        # A gun kill can occur later on a different graphics preset. Require
        # each body in the very next snapshot, not at a guessed kill time.
        if not transferred <= models.keys():
            print(path, time, 'missing corpse slots', sorted(transferred - models.keys()))
            return False
        frames.append((time, models))
        transferred.update(re.findall(r'Zombie Survive: corpse slot (\d+)', block))
    if len(frames) != 70 or frames[0][0] > 15.6 or frames[-1][0] < 48 or transferred != slots:
        return False
    live = set(re.findall(r'CI_POS ent (\d+) ', text))
    initial = {handle for ent, (handle, _) in frames[0][1].items() if ent in live}
    if len(initial) != 4:
        return False
    # The Ghoul model must survive the change from bot edict to bodyque.
    for time, models in frames:
        handles = [h for e, (h, _) in models.items() if e in live or e in slots]
        if len(handles) != 4 or set(handles) != initial:
            print(path, time, 'live + corpse handles', handles, 'expected', sorted(initial))
            return False
    since = next((t for t, models in frames if slots <= models.keys()), None)
    if since is None or frames[-1][0] - since < 30:
        print(path, 'need 30 seconds after last handoff', since, frames[-1][0])
        return False
    resting = [tuple(models[e] for e in sorted(slots)) for t, models in frames if t >= 25]
    print(path, 'bodies', len(slots), 'samples', len(frames), 'since', since, 'last', frames[-1][0], 'rest', resting[-1])
    return len(resting) == 3 and len(set(resting)) == 1 and text.count('corpse bodyque frozen on') == len(slots)


if __name__ == '__main__':
    sys.exit(not (sys.argv[1:] and all([check(path) for path in sys.argv[1:]])))
