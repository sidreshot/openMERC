#!/usr/bin/python3
"""Compare a sudctf1/2 ladder run with the same run with ladder_exit 1.
Use the --ladder-pose fixtures from common_base_room.py or its 12-bot
--column. Keep the same FPS cap, om_botdebug 7, and god mode in both.
"""
import argparse
import re
from pathlib import Path


def check(before, after):
    logs = [p.read_text(errors='replace') for p in (before, after)]
    for log in logs:
        assert 'ShutdownGame' in log and 'godmode ON' in log
        assert not re.search(r'ERROR:|SnapPosition|overflow|ZOMBIE WINS|omsetpos ', log)
    for kind in ('POS', 'LADDER', 'HIT'):
        a, b = [re.findall(rf'CI_{kind} ent .*', log) for log in logs]
        assert a and a == b, f'{kind} changed: {len(a)} / {len(b)}'
    actors = set(re.findall(r'CI_POS ent (\d+) ', logs[1]))
    assert len(actors) in (3, 12)
    total = 0
    for ent in sorted(actors):
        poses = re.findall(rf'CI_FEET ent {ent} t ([\d.]+) anim (\S+) ground (\d)', logs[1])
        climbs = [i for i, (_, clip, _) in enumerate(poses) if clip == 'std_xladder_up_a_a']
        assert climbs, f'{ent}: never climbed'
        end = climbs[-1]
        # A follower may lose contact below the lip and grab the rungs again.
        assert not any(clip == 'std_jrun_fwd_a_a' for _, clip, _ in poses[:end]), f'{ent}: early takeoff'
        land = next(i for i in range(end + 1, len(poses)) if poses[i][2] == '1')
        assert land > end + 1, f'{ent}: no airborne exit'
        for i in range(end + 1, land):
            t, clip, _ = poses[i]
            assert round(float(t) - float(poses[i-1][0]), 2) == .1
            assert clip == 'std_jrun_fwd_a_a', (ent, t, clip)
            total += 1
        assert poses[land][1] not in ('std_jrun_fwd_a_a', 'std_xladder_up_a_a'), (ent, poses[land])
    print(after, 'climbers', len(actors), 'airborne samples', total, 'positions, ladders and hits match')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before', type=Path)
    parser.add_argument('after', type=Path)
    args = parser.parse_args()
    check(args.before, args.after)
