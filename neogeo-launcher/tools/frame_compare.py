#!/usr/bin/env python3
"""Compares two image sequences (one PPM per frame), e.g. the launcher against Geolith.

  frame_compare.py <prefixA> <prefixB> [--tol 2] [--max-offset 3000] [--out diffdir]

prefixA/prefixB: files prefixNNNNNN.ppm (launcher: --shot-every 1:prefix, lr_harness:
--every 1:prefix). B may be shifted in time (different loading times, real BIOS): the offset is
found from the content (first image of A with content that also occurs in B). Then image by image;
a pixel counts as equal if every colour channel differs by at most --tol (rounding of the 5-bit
colours). Images of different height are compared centred.
For local tests only; the images come from the user's games and stay local.
"""
import argparse, glob, os, re, sys
import numpy as np
from PIL import Image

def load_seq(prefix):
    seq = {}
    for f in glob.glob(glob.escape(prefix) + '[0-9]' * 6 + '.ppm'):
        seq[int(re.search(r'(\d{6})\.ppm$', f).group(1))] = f
    return dict(sorted(seq.items()))

def img(path, h=None):
    a = np.asarray(Image.open(path).convert('RGB')).astype(np.int16)
    if h is not None and a.shape[0] != h:          # crop centred
        t = (a.shape[0] - h) // 2
        a = a[t:t + h]
    return a

def mismatch(a, b, tol):
    if a.shape != b.shape: return a.shape[0] * a.shape[1]
    return int((np.abs(a - b).max(axis=2) > tol).sum())

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('a'); ap.add_argument('b')
    ap.add_argument('--tol', type=int, default=2); ap.add_argument('--out')
    ap.add_argument('--max-offset', type=int, default=3000)
    ap.add_argument('--refine', type=int, default=8, help='refine the offset within +-N using moving images')
    ap.add_argument('--track', type=int, default=0, metavar='N',
                    help='align piecewise: track the offset per moving image within +-N '
                         '(needed when loading times differ, e.g. HLE against a real BIOS)')
    a = ap.parse_args()
    A, B = load_seq(a.a), load_seq(a.b)
    if not A or not B: sys.exit('no images found')
    h = min(img(next(iter(A.values()))).shape[0], img(next(iter(B.values()))).shape[0])
    # anchor image: first image of A that clearly differs from its predecessor and is not black
    fa = list(A)
    anchor = None
    for i in range(1, len(fa)):
        x = img(A[fa[i]], h)
        if x.max() > 0 and mismatch(x, img(A[fa[i - 1]], h), a.tol) > 500:
            anchor = fa[i]; break
    if anchor is None: sys.exit('no anchor image with a scene change in A')
    xa, prev = img(A[anchor], h), img(A[anchor - 1], h) if anchor - 1 in A else None
    # offset: image in B that equals the anchor and whose predecessor equals the predecessor
    best = None
    for fb in B:
        if abs(fb - anchor) > a.max_offset: continue
        m = mismatch(xa, img(B[fb], h), a.tol)
        if best is None or m < best[1]: best = (fb, m)
        if m == 0 and (prev is None or fb - 1 not in B or mismatch(prev, img(B[fb - 1], h), a.tol) == 0):
            best = (fb, 0); break
    off = best[0] - anchor
    print(f'anchor A{anchor} ~ B{best[0]} (residual {best[1]} pixels) -> offset {off:+d} frames')
    # Still images make the anchor ambiguous: refine the offset within +-a.refine, using images with motion
    # (change from the predecessor) - the offset with the most equal images wins.
    moving = [f for f in fa[1:] if f - 1 in A and mismatch(img(A[f], h), img(A[f - 1], h), a.tol) > 0]
    sample = moving[::max(1, len(moving) // 200)][:200]
    if sample and a.refine:
        score = {}
        for o in range(off - a.refine, off + a.refine + 1):
            score[o] = sum(1 for f in sample if f + o in B and mismatch(img(A[f], h), img(B[f + o], h), a.tol) == 0)
        o2 = max(score, key=lambda o: (score[o], -abs(o - off)))
        if o2 != off:
            print(f'offset refined over {len(sample)} moving images: {off:+d} -> {o2:+d} '
                  f'({score[o2]} instead of {score[off]} hits)')
        off = o2
    if a.track:
        track(A, B, fa, anchor, off, h, a)
        return
    same = diff = 0; first = []
    for f in fa:
        if f < anchor or f + off not in B: continue
        m = mismatch(img(A[f], h), img(B[f + off], h), a.tol)
        if m == 0: same += 1
        else:
            diff += 1
            if len(first) < 10: first.append((f, m))
    print(f'compared: {same + diff} images, equal: {same}, different: {diff}')
    for f, m in first:
        print(f'  A{f} / B{f + off}: {m} pixels differ')
    if a.out and first:
        os.makedirs(a.out, exist_ok=True)
        for f, m in first[:5]:
            x, y = img(A[f], h), img(B[f + off], h)
            d = (np.abs(x - y).max(axis=2) > a.tol)
            vis = np.concatenate([x, y, np.where(d[..., None], [255, 0, 255], x // 3)], axis=1).astype(np.uint8)
            Image.fromarray(vis).save(os.path.join(a.out, f'diff_{f:06d}.png'))
        print(f'diff images (A | B | differences magenta): {a.out}')

def track(A, B, fa, anchor, off, h, a):
    """For every moving image of A, look for an equal image in B (window +-a.track around the last
    offset found, nearest offset first). Result: share of A's moving images that B shows exactly,
    and the sections where that fails."""
    hits = miss = 0; misses = []; shifts = []
    cache = {}
    def bimg(f):
        if f not in cache:
            if len(cache) > 4000: cache.clear()
            cache[f] = img(B[f], h)
        return cache[f]
    prev = None
    for f in fa:
        if f <= anchor: continue
        x = img(A[f], h)
        if prev is not None and mismatch(x, prev, a.tol) == 0:
            prev = x; continue                       # still image: says nothing about the offset
        prev = x
        found = None
        for d in sorted(range(-a.track, a.track + 1), key=abs):
            if f + off + d in B and mismatch(x, bimg(f + off + d), a.tol) == 0:
                found = off + d; break
        if found is None:
            miss += 1
            if len(misses) < 400: misses.append(f)
        else:
            hits += 1
            if found != off: shifts.append((f, off, found))
            off = found
    tot = hits + miss
    print(f'moving images: {tot}, found in B: {hits} ({100.0 * hits / max(1, tot):.1f} %), not found: {miss}')
    for f, o1, o2 in shifts[:15]:
        print(f'  offset from A{f}: {o1:+d} -> {o2:+d}')
    if misses:
        runs = []; s0 = p0 = misses[0]
        for f in misses[1:]:
            if f - p0 > 3: runs.append((s0, p0)); s0 = f
            p0 = f
        runs.append((s0, p0))
        print('sections without a counterpart in B (A frames):', ', '.join(f'{x}-{y}' for x, y in runs[:20]))
        if a.out:
            os.makedirs(a.out, exist_ok=True)
            for x, y in runs[:6]:
                f = x
                xb = min((o for o in range(off - a.track, off + a.track + 1) if f + o in B),
                         key=lambda o: mismatch(img(A[f], h), bimg(f + o), a.tol), default=None)
                if xb is None: continue
                p, q = img(A[f], h), bimg(f + xb)
                d = (np.abs(p - q).max(axis=2) > a.tol)
                vis = np.concatenate([p, q, np.where(d[..., None], [255, 0, 255], p // 3)], axis=1).astype(np.uint8)
                Image.fromarray(vis).save(os.path.join(a.out, f'track_{f:06d}.png'))
            print(f'diff images to the most similar B image: {a.out}')

if __name__ == '__main__':
    main()
