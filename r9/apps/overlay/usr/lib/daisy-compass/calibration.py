# SPDX-License-Identifier: GPL-2.0-only
"""Local hard-iron trial. No model is returned for a flat or inconsistent path."""
from math import dist, isfinite, sqrt
from statistics import median

def fraction(v,q):
    a=sorted(v)
    return a[round((len(a)-1)*q)]

def solve(m):
    for i in range(3):
        j=max(range(i,3),key=lambda k:abs(m[k][i]))
        m[i],m[j]=m[j],m[i]
        d=m[i][i]
        if abs(d)<1e-7:
            raise ValueError('rank')
        m[i]=[v/d for v in m[i]]
        for k in range(3):
            if i!=k:
                d=m[k][i]
                m[k]=[v-d*w for v,w in zip(m[k],m[i])]
    return [v[-1] for v in m]

def sphere(samples):
    # Work about the centroid to avoid loss of precision with large biases.
    mean=[sum(a)/len(a) for a in zip(*samples)]
    mat=[[0.]*4 for _ in range(3)]
    for v in samples:
        row=[x-y for x,y in zip(v,mean)]
        row.append(sum(x*x for x in row)/2)
        for i in range(3):
            for j in range(4):
                mat[i][j]+=row[i]*row[j]
    return [x+y for x,y in zip(mean,solve(mat))]

def fit(points):
    selected=points
    for _ in range(4):
        center=sphere(selected)
        radii=[dist(v,center) for v in points]
        r=median(radii)
        residuals=[abs(s-r) for s in radii]
        threshold=max(2.5,4.5*median(residuals))
        selected=[v for v,e in zip(points,residuals) if e<=threshold]
        if len(selected)<len(points)*.80:
            raise ValueError('unstable')
    if not all(isfinite(x) for x in center+[r]) or r<20 or r>75:
        raise ValueError('radius')
    # Both ends of each phone axis must have been presented to the field.
    sides=[sum(sign*(v[i]-center[i])>r*.55 for v in selected)
           for i in range(3) for sign in (-1,1)]
    if min(sides)<max(4,len(points)*.015):
        raise ValueError('coverage')
    if fraction(residuals,.9)>max(4.,.14*r):
        raise ValueError('scatter')
    return center,r,sides

def estimate(data,complete):
    """Input tuples contain elapsed seconds and unadjusted X,Y,Z in µT."""
    if not complete or len(data)<480:
        return dict(accepted=False,reason='short')
    pts=[v[1:] for v in data]
    spans=[round(max(u)-min(u),2) for u in zip(*pts)]
    if min(spans)<32:
        return dict(accepted=False,reason='coverage',spans=spans)
    try:
        halves=[[v[1:] for v in data if (v[0]<30)==first] for first in (True,False)]
        if min(map(len,halves))<230:
            raise ValueError('short')
        a,b=map(fit,halves)
        c,r,sides=fit(pts)
        repeat=dist(a[0],b[0])
        validation=[abs(dist(v,model[0])-model[1]) for part,model in
                    zip(halves,(b,a)) for v in part]
        p90=fraction(validation,.90)
        if repeat>min(7.,r*.15) or abs(a[1]-b[1])>5 or p90>max(5.,r*.17):
            return dict(accepted=False,reason='repeat',spans=spans,
                        repeat_uT=round(repeat,3),cross_p90=round(p90,3))
        return dict(accepted=True,reason='two_halves',spans=spans,
                    center_uT=[round(x,4) for x in c],radius_uT=round(r,4),
                    halves=[{'center':[round(x,4) for x in fit_[0]],
                             'radius':round(fit_[1],4)} for fit_ in (a,b)],
                    repeat_uT=round(repeat,3),cross_p90=round(p90,3),sides=sides)
    except (ValueError,ZeroDivisionError) as e:
        return dict(accepted=False,reason=str(e),spans=spans)
