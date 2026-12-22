#!/usr/bin/python3
"""Campaign: local omkill followed by a visible fall with om_ragdoll_debug 1."""
from pathlib import Path
import re, sys
from ragdoll_joints import poses, angles
s=Path(sys.argv[1]).read_text(errors='replace')
assert 'ShutdownGame' in s and not re.search(r'ERROR:|overflow|SnapPosition|Segmentation fault|\bnan\b',s,re.I)
slots=re.findall(r'RD_BEGIN (\d+) id (\d+)',s)
assert len(slots)==int(sys.argv[2]),slots
frames=poses(s)
visible=0
for slot,handle in slots:
    assert re.search(r'RD_BIND '+slot+r' live 1 ',s)
    f=frames[slot]; end=max(f)
    assert 30<=end<=450 and f[0][12][2]-f[end][12][2]>18,(slot,end,f[0][12],f[end][12])
    assert len(re.findall(r'RD_REST '+slot+' ',s))==1
    assert len(re.findall(r'RD_SP_DONE '+slot+' ',s))==1
    for t,p in f.items():
        if t>=20:
            assert all(abs(side)<16 and -6<=bend<=123 for _,_,bend,side in angles(p)),(slot,t,angles(p))
    z=[float(v) for v in re.findall(r'RD_DRAW -'+handle+r' \S+ frame \d+ head (\S+)',s)]
    print(slot,handle,end,f[0][12][2],f[end][12][2],len(z),z[-1:])
    if z and max(z)-z[-1]>18 and abs(z[-1]-f[end][12][2])<1 and len(set(z[-4:]))==1:visible+=1
assert visible>=int(sys.argv[3]),visible
