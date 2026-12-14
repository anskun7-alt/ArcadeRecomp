#!/usr/bin/env python3
"""Compares the launcher (HLE BIOS) with Geolith (real CD BIOS) image by image - milestone M3.

  geolith_compare.py <dir|disc.chd>... [--report build/m3/geolith_report.md] [--jobs 4]
                     [--frames 4000] [--every 4] [--keep]

Per disc:
  1. Without input: launcher 1600 frames, Geolith 4000 frames. Offset by cross-correlation over all
     launcher images with content (Geolith shows the BIOS boot sequence first; animated title and
     demo screens work with this, unlike searching for a single image).
  2. With the key script of the recompilation pipeline (start/A), shifted by the offset for Geolith.
  3. scene_compare.scene(): scene comparison (mean colour deviation to the most similar Geolith
     image); reported: share < 8 in the first 2000 frames and overall, sections with deviation >= 20.

Geolith settings (trial run AoF2: title image pixel-identical, deviation at most 1):
region Japan (like the HLE), loading without drive time, no overscan crop, raw palette.
Images are written to build/m3/<game>/ and deleted after evaluation (unless --keep).
For local tests only: images come from the user's games and stay local.
"""
import argparse, concurrent.futures as cf, glob, os, re, shutil, subprocess, sys, threading
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from scene_compare import scene, best_offset

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LAUNCHER = os.path.join(ROOT, 'build/cmake/neogeo-launcher')
HARNESS = os.path.join(ROOT, 'build/lr_harness')
# Geolith libretro core (reference only, not part of the repository): NGL_GEOLITH_CORE, else a checkout of
# geolith-libretro in a tools/ folder next to this repository
GEOLITH = os.environ.get('NGL_GEOLITH_CORE') or os.path.normpath(
    os.path.join(ROOT, '..', 'tools', 'geolith-libretro', 'libretro', 'geolith_libretro.so'))
GEO_SYS = os.path.join(ROOT, 'build/geolith_sys')
GEO_OPTS = ['geolith_region=jp', 'geolith_cd_skip_loading=enabled', 'geolith_memcard=off',
            'geolith_overscan_l=0', 'geolith_overscan_r=0', 'geolith_overscan_t=0', 'geolith_overscan_b=0',
            'geolith_palette=raw']
PRESSES = ['700:s', '900:s', '1000:a', '1100:s', '1200:a', '1400:a', '1600:a', '2000:a', '2400:s']

def run(cmd, timeout=1800):
    subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=timeout)

def ours(disc, frames, every, prefix, presses):
    cmd = [LAUNCHER, disc, '--no-card', '--headless', str(frames), '--interpreter',
           '--shot-every', f'{every}:{prefix}']
    for p in presses: cmd += ['--press', p]
    run(cmd)

def geolith(disc, frames, every, prefix, presses):
    cmd = [HARNESS, GEOLITH, disc, '--sys', GEO_SYS, '--frames', str(frames), '--every', f'{every}:{prefix}']
    for o in GEO_OPTS: cmd += ['--opt', o]
    for p in presses: cmd += ['--press', p]
    run(cmd)

def frames_of(prefix):
    return sorted((int(m.group(1)), f) for f in glob.glob(glob.escape(prefix) + '[0-9]' * 6 + '.ppm')
                  if (m := re.search(r'(\d{6})\.ppm$', f)))

def img(path):
    return np.asarray(Image.open(path).convert('RGB')).astype(np.int16)

def same(a, b, tol=2, limit=50):
    h = min(a.shape[0], b.shape[0]); w = min(a.shape[1], b.shape[1])
    ca = a[(a.shape[0] - h) // 2:][:h, (a.shape[1] - w) // 2:][:, :w]
    cb = b[(b.shape[0] - h) // 2:][:h, (b.shape[1] - w) // 2:][:, :w]
    return int((np.abs(ca - cb).max(axis=2) > tol).sum()) < limit

def first_match(seq, ref):
    for n, f in seq:
        if same(img(f), ref): return n
    return None

def compare(disc, a):
    name = os.path.basename(disc)[:-4]
    work = os.path.join(ROOT, 'build/m3', re.sub(r'[^A-Za-z0-9]+', '_', name))
    shutil.rmtree(work, ignore_errors=True); os.makedirs(work)
    try:
        # 1. offset without input
        ours(disc, 1600, a.every, f'{work}/n_a', [])
        geolith(disc, 4000, a.every, f'{work}/n_b', [])
        if not frames_of(f'{work}/n_a') or not frames_of(f'{work}/n_b'): return name, 'error (no images)', ''
        off, fit = best_offset(f'{work}/n_a', f'{work}/n_b', lo=a.off_lo, hi=a.off_hi)
        if off is None: return name, 'no image with content (launcher single-coloured)', ''
        # 2. with input
        shifted = [f'{int(p.split(":")[0]) + off}:{p.split(":")[1]}' for p in PRESSES]
        ours(disc, a.frames, a.every, f'{work}/i_a', PRESSES)
        geolith(disc, a.frames + off, a.every, f'{work}/i_b', shifted)
        res = scene(f'{work}/i_a', f'{work}/i_b', off)
        if not res: return name, 'error (no images with content)', ''
        v = np.array([x[1] for x in res]); early = np.array([x[1] for x in res if x[0] < 2000] or [99.0])
        bad = [n for n, x in res if x >= 20]
        runs = []
        for n in bad:
            if runs and n - runs[-1][1] <= 2 * a.every: runs[-1][1] = n
            else: runs.append([n, n])
        return name, (f'start to 2000: {100 * float((early < 8).mean()):.0f} % equal (median {float(np.median(early)):.1f}); '
                      f'overall: {100 * float((v < 8).mean()):.0f} %; offset {off:+d}'), \
            ', '.join(f'{x}-{y}' for x, y in runs[:8])
    finally:
        if not a.keep: shutil.rmtree(work, ignore_errors=True)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('paths', nargs='+'); ap.add_argument('--report', default=os.path.join(ROOT, 'build/m3/geolith_report.md'))
    ap.add_argument('--jobs', type=int, default=4); ap.add_argument('--frames', type=int, default=4000)
    ap.add_argument('--every', type=int, default=4); ap.add_argument('--keep', action='store_true')
    # Geolith's BIOS boot sequence takes ~900 frames; without a limit the cross-correlation locked onto a
    # later phase of demo loops (offset ~3000, SS2/Breakers/Sengoku)
    ap.add_argument('--off-lo', type=int, default=700); ap.add_argument('--off-hi', type=int, default=1400)
    a = ap.parse_args()
    discs = []
    for p in a.paths:
        discs += sorted(glob.glob(os.path.join(p, '*.chd'))) if os.path.isdir(p) else [p]
    os.makedirs(os.path.dirname(a.report), exist_ok=True)
    rows, lock = {}, threading.Lock()
    def one(d):
        try: row = compare(d, a)
        except Exception as e: row = (os.path.basename(d)[:-4], f'error ({type(e).__name__})', '')
        with lock:
            rows[row[0]] = row
            print(f'{row[0][:45]:45s} {row[1]}', flush=True)
            with open(a.report + '.tmp', 'w') as f:
                f.write('| Game | Match with Geolith (scenes) | Sections with deviation >= 20 (launcher frames) |\n|---|---|---|\n')
                for k in sorted(rows): f.write('| ' + ' | '.join(rows[k]) + ' |\n')
            os.replace(a.report + '.tmp', a.report)
    with cf.ThreadPoolExecutor(a.jobs) as ex: list(ex.map(one, discs))

if __name__ == '__main__':
    main()
