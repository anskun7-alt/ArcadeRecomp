#!/usr/bin/env python3
"""Scene comparison of two image sequences (launcher against Geolith), robust against small time offsets.

  scene_compare.py <prefixA> <prefixB> <offset>

Every image of A (scaled down to 80x56, height centred on 224) is compared with the most similar image
of B in a window around the tracked offset (mean colour deviation 0-255). Single-coloured images do not
count. On a tie (static images) the candidate nearest the previous offset wins.
Calibration AoF2 (same game flow, fights diverge at the end): median 3.4, 83 % < 8.
"""
import sys,glob,re
import numpy as np
from PIL import Image
def load(prefix):
    d={}
    for f in glob.glob(glob.escape(prefix)+'[0-9]'*6+'.ppm'):
        n=int(re.search(r'(\d{6})\.ppm$',f).group(1))
        im=Image.open(f).convert('RGB')
        if im.height!=224: t=(im.height-224)//2; im=im.crop((0,t,320,t+224))
        d[n]=np.asarray(im.resize((80,56),Image.BILINEAR)).astype(np.float32)
    return d
def best_offset(a_prefix, b_prefix, lo=-800, hi=3200, step=4):
    """Offset by cross-correlation: mean deviation over all images with content, minimum over the offset."""
    A = load(a_prefix); B = load(b_prefix)
    ka = [n for n in sorted(A) if A[n].std() >= 5]
    if not ka or not B: return None, None
    best = (1e9, None)
    for off in range(lo, hi + 1, step):
        vals = [float(np.abs(A[n] - B[n + off]).mean()) for n in ka if (n + off) in B]
        if len(vals) < max(8, len(ka) // 2): continue
        v = float(np.mean(vals))
        if v < best[0]: best = (v, off)
    return best[1], best[0]

def scene(a_prefix,b_prefix,off,win=400,step=4,tol=1.5):
    A=load(a_prefix); B=load(b_prefix); drift=off; res=[]
    for n in sorted(A):
        a=A[n]
        if a.std()<5: continue                       # (almost) single-coloured: no verdict, do not track the offset
        cand=[(float(np.abs(a-B[m]).mean()),m) for m in range(n+drift-win, n+drift+win+1, step) if m in B]
        if not cand: continue
        best=min(v for v,_ in cand)
        # Tie (static images with sparkle/noise): all candidates up to best+tol count as equal, the one
        # nearest the previous offset wins - otherwise the offset drifts away over static titles (SS2: 904 ->
        # 252 in 200 frames, after which no image matched)
        bn=min((abs(m-(n+drift)),m) for v,m in cand if v<=best+tol)[1]
        if bn is not None and best<6: drift=bn-n
        res.append((n,best))
    return res
if __name__=='__main__':
    r=scene(sys.argv[1],sys.argv[2],int(sys.argv[3]))
    v=np.array([x[1] for x in r])
    print('images',len(v),'median',round(float(np.median(v)),2),'90%',round(float(np.percentile(v,90)),2),'max',round(float(v.max()),2))
    for t in (2,4,8,12,20): print(f'  < {t}: {100*float((v<t).mean()):.1f} %')
    print('  worst:',[(n,round(x,1)) for n,x in sorted(r,key=lambda y:-y[1])[:6]])
