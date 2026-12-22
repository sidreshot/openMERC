#!/usr/bin/python3
"""With om_ragdoll_debug 1: reject sideways and reverse knee bends in a flat yard."""
from pathlib import Path
from math import asin, atan2, degrees, sqrt
from itertools import combinations
import re,sys

def sub(a,b):return tuple(x-y for x,y in zip(a,b))
def add(a,b):return tuple(x+y for x,y in zip(a,b))
def mul(a,f):return tuple(x*f for x in a)
def dot(a,b):return sum(x*y for x,y in zip(a,b))
def length(a):return sqrt(dot(a,a))
def unit(a):return mul(a,1/length(a))
def cross(a,b):return tuple(a[i-2]*b[i-1]-a[i-1]*b[i-2] for i in range(3))
def angles(p):
    up=unit(sub(add(p[0],p[6]),add(p[3],p[9])))
    f=unit(cross(up,sub(p[6],p[0])))
    x=cross(f,up)
    def leg(i):
        a=unit(sub(p[i+1],p[i])); b=unit(sub(p[i+2],p[i+1]))
        hinge=unit(sub(x,mul(a,dot(x,a))))
        pole=cross(hinge,a)
        return (degrees(atan2(dot(a,f),-dot(a,up))), degrees(asin(dot(a,x)))*(1 if i==9 else -1),
                degrees(atan2(-dot(b,pole),dot(b,a))), degrees(asin(dot(b,hinge))))
    return leg(3),leg(9)

def poses(s):
    frames={}
    for slot,t,j,x,y,z in re.findall(r'RD_XYZ (\d+) (\d+) (\d+) (\S+) (\S+) (\S+)',s):
        frames.setdefault(slot,{}).setdefault(int(t),{})[int(j)]=(float(x),float(y),float(z))
    return frames

def overlap(p,q):
    # Sample along each bone independently of the solver's segment minimizer.
    links=[(3,4,3.7),(4,5,3),(9,10,3.7),(10,11,3),
           (0,1,2.7),(1,2,2.3),(6,7,2.7),(7,8,2.3),
           (0,6,5.8),(3,9,5.6),(0,3,5),(6,9,5),(12,12,5.6)]
    worst=0
    for i,j,r in links:
        for k in range(13):
            point=add(p[i],mul(sub(p[j],p[i]),k/12))
            for a,b,r2 in links:
                u=sub(point,q[a]); v=sub(q[b],q[a])
                t=max(0,min(1,dot(u,v)/max(.0001,dot(v,v))))
                worst=max(worst,r+r2-length(sub(u,mul(v,t))))
    return worst

if __name__=='__main__':
    for path in sys.argv[1:]:
        s=Path(path).read_text(errors='replace'); data=poses(s); failures=[]
        assert data and 'ShutdownGame' in s and not re.search(r'ERROR:|overflow|SnapPosition|\bnan\b|Segmentation fault',s,re.I)
        for slot,frames in data.items():
            assert 0 in frames and len(frames)>3
            print(slot,'first/final (hip flex, spread, knee flex, side bend)',*[tuple(tuple(round(x,1) for x in leg) for leg in angles(frames[t])) for t in (0,max(frames))])
            for t,p in frames.items():
                if t<20:continue
                for flex,spread,bend,side in angles(p):
                    if abs(side)>16 or bend < -6 or bend>123 or not -34<=flex<=100 or not -15<=spread<=48:
                        failures.append((slot,t,tuple(round(v,2) for v in (flex,spread,bend,side))))
        final=[f[max(f)] for f in data.values()]
        penetration=max((overlap(p,q) for p,q in combinations(final,2)),default=0)
        assert set(re.findall(r'RD_REST (\d+) ',s))==set(data)
        print('out of bounds',len(failures),failures[:3],'overlap',round(penetration,3))
        assert not failures and penetration<1
