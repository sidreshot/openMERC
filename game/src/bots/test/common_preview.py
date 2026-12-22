#!/usr/bin/python3
"""Check the actual three-bot menu preset, not a developer common_*.cfg.
Fresh -user, +set s_disable 0 +set s_om_debug 12 +set s_om_focusmute 0
+set s_om_wavefile <absolute.wav> +set om_botdebug 5 +set cheats 1.
Set om_survival_test_player_spot "168 -96 40 180", t10.7 cmd heretic,
t21 quit, exec menus/om_survival_preview.cfg. No common_* overrides.
For --breakaway at fixedtime 100000 schedule t15.6 cmd omsetpos 320 -704 164 180 0
and quit at t24. CI_FEET precedes the decision for that tick.
Pass --vocals for the packaged infected voice bank, not the stock fallback.
For --doorway use spot "114 584 69 -95", t10.8 cmd omsetpos 114 584 69 -95 8,
wall_shoulder and fan 1. Compare jamb 0/1 through t21 with godmode.
For --pursuit use the doorway setup, t18.6 cmd omsetpos 320 -704 164 180 0,
t40 quit. Use separately from --doorway; the target moves before t20.
"""
import argparse
import re
import sys
from pathlib import Path


def check(path, breakaway, vocals=False, doorway=False, pursuit=False):
    text = path.read_text(errors='replace')
    if not all(s in text for s in ('execing menus/om_survival_preview.cfg', 'godmode ON',
                                    'writing the output to', 'ShutdownGame')):
        return False
    heard = re.findall(r'CI_HEARD ent (\d+) caller (\d+) target 1 t (\S+)', text)
    pack = {ent for row in heard for ent in row[:2]}
    sounds = [name.lower() for name, ent in re.findall(r'OMsnd: .*? start (\S+) ent (\d+) ', text)
              if ent in pack]
    # The legacy bite plays on the victim, not on an infected entity.
    dogs = len(re.findall(r'OMsnd: .*? start enemy/dog/', text, re.I))
    cry, idle = ('infected/cry', 'infected/idle') if vocals else ('/scream', '/choke')
    calls = sum(cry in name for name in sounds)
    swings = re.findall(r'CI_WIND ent (\d+) target 1 t (\S+) anim (\S+) dist (\S+)', text)
    hits = re.findall(r'CI_HIT ent (\d+) target 1 t (\S+)', text)
    print(path.parent.name, 'dogs', dogs, 'calls', calls, 'swings', len(swings), 'hits', len(hits))
    if len(pack) != 3 or dogs or calls != 1 or not any(idle in name for name in sounds):
        return False
    holds = re.findall(r'CI_HOLD ent (\d+) t (\S+) at \(([^)]+)\) speed (\S+)', text)
    if len(holds) != 4 or len({(e, xyz) for e, _, xyz, _ in holds}) != 1:
        return False
    ticks = [round(float(t) * 10) for _, t, _, _ in holds]
    if ticks != list(range(ticks[0], ticks[0] + 4)) or any(float(h[3]) for h in holds):
        return False
    if any(caller != holds[0][0] or round(float(t) * 10) != ticks[-1] for _, caller, t in heard):
        return False
    if vocals:
        if not all(any(name.startswith('infected/' + k) for name in sounds) for k in ('rush', 'strike')):
            return False
    elif not any('/hit' in name and '/dth/' in name for name in sounds):
        return False
    if not hits or not swings or any(float(s[3]) > 120 for s in swings):
        return False
    winds = {(e, round(float(t) * 10)) for e, t, _, _ in swings}
    if any((e, round(float(t) * 10) - 1) not in winds for e, t in hits):
        return False
    if doorway:
        recent = {e for e, t in hits if 20 < float(t) <= 21}
        print('doorway first hit', hits[0], 'recent attackers', sorted(recent), 'missing', sorted(pack - recent))
        if (recent != pack or float(hits[0][1]) > 17.1 or 'omsetpos 114.0 584.0' not in text or
                re.search(r'ERROR:|SnapPosition|CI_MISS |ZOMBIE WINS', text)):
            return False
        poses = {(e, round(float(t) * 10)): a for e, t, a in re.findall(
            r'CI_FEET ent (\d+) t (\S+) anim (\S+)', text)}
        if any(poses.get((e, round(float(t) * 10) + 1)) != a for e, t, a, _ in swings):
            return False
        for e in pack:
            motions = [clip for ent, _, clip, _ in swings if ent == e]
            if len(set(motions)) < 2 or any(a == b for a, b in zip(motions, motions[1:])):
                return False
    if pursuit:
        after = text.partition('omsetpos 320.0 -704.0')[2]
        caught = set(re.findall(r'CI_HIT ent (\d+) target 1 ', after))
        print('caught after escape', sorted(caught), 'missing', sorted(pack - caught))
        if (caught != pack or 'omsetpos 114.0 584.0' not in text or
                re.search(r'ERROR:|SnapPosition|ZOMBIE WINS', text)):
            return False
    if breakaway:
        after = text.partition('omsetpos 320.0 -704.0')[2]
        frames = {(e, round(float(t) * 10)): a for e, t, a in re.findall(
            r'CI_FEET ent (\d+) t (\S+) anim (\S+)', after)}
        running = [(e, round(float(t) * 10) + 1) for e, t, d, v in re.findall(
            r'CI_FRAME ent (\d+) state chase t (\S+) dist (\S+) speed (\S+)', after)
                   if float(d) > 200 and float(v) > 180]
        bad = [(e, tick, frames.get((e, tick))) for e, tick in running
               if frames.get((e, tick)) in ('std_mslash_n_kp_n', 'std_tknife_n_k_a', 'std_epushover_n_pk_a')]
        print('running', len(running), 'stale swings', bad)
        if bad or not any((e, t - i) in winds for e, t in running for i in range(1, 9)):
            return False
        if not all(key in frames for key in running) or not any(frames[key] == 'cch_r_n_pk_n' for key in running):
            return False
    return any({'std_mslash_n_kp_n', 'std_tknife_n_k_a'} <= {a for e, _, a, _ in swings if e == ent}
               for ent in pack)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--breakaway', action='store_true')
    parser.add_argument('--vocals', action='store_true')
    parser.add_argument('--doorway', action='store_true')
    parser.add_argument('--pursuit', action='store_true')
    parser.add_argument('logs', nargs='+', type=Path)
    args = parser.parse_args()
    sys.exit(not all([check(p, args.breakaway, args.vocals, args.doorway, args.pursuit) for p in args.logs]))
