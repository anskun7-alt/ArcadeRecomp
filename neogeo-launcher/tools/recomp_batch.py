#!/usr/bin/env python3
"""Recompiles all games (NGCD images, cartridge sets, .neo files also in sub folders) in a directory and checks every result
bit-exactly against the interpreter (RAM/VRAM/Z80 hash per frame).
  recomp_batch.py <dir> <report.md> [--frames N] [--resume] [--coverage N] [--seeds 1,2,3,4] [--jobs J]

--coverage N: coverage test with N frames of untrained random input (NGL_RANDOM_INPUT) per seed
from --seeds, also bit-exact against the interpreter; reports the addresses that had to run in the
interpreter and the smallest AOT share.

Speed-ups without loss of accuracy:
  --jobs J      J games at once (NGL_MEM_GB is split between the games)
  Interpreter reference runs are cached (~/.cache/neogeo-launcher/interp/); the key contains the
  hash of the launcher binary, the disc (path, size, time), frames and input - if the runtime
  changes, they are recomputed. Interpreter and recompiled code run at the same time.

--resume takes over the rows of an existing report and skips those games. Start long runs as a
separate service with a memory limit (survives terminal/session, OOM only hits the service):
  systemd-run --user --unit=ngl-recomp-batch --collect -p MemoryMax=12G --working-directory=$PWD \
    /bin/sh -c 'python3 tools/recomp_batch.py ... --resume >> build/recomp_batch.log 2>&1'"""
import argparse, glob, hashlib, os, subprocess, sys, tempfile, threading, time
import concurrent.futures as cf
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from recomp_ngcd import run_tail

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.environ.get('NGL_BIN_DIR', os.path.join(ROOT, 'build/cmake'))
LAUNCHER = os.path.join(BIN, 'neogeo-launcher')
PRESSES = ['700:s', '900:s', '1000:a', '1100:s', '1200:a', '1400:a', '1600:a', '2000:a', '2400:s']
CACHE = os.path.join(os.environ.get('XDG_CACHE_HOME') or os.path.join(os.path.expanduser('~'), '.cache'),
                     'neogeo-launcher', 'interp')

def file_hash(path):
    h = hashlib.sha1()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''): h.update(block)
    return h.hexdigest()

LAUNCHER_HASH = file_hash(LAUNCHER) if os.path.exists(LAUNCHER) else 'none'

def hashrun(disc, frames, out, extra, random_seed=None):
    env = dict(os.environ, NGL_HASHLOG=out)
    cmd = [LAUNCHER, disc, '--no-card', '--headless', str(frames)]
    if random_seed is None:
        for p in PRESSES: cmd += ['--press', p]
    else:
        env['NGL_RANDOM_INPUT'] = str(random_seed)
    return run_tail(cmd + extra, env=env, timeout=1800)

def interp_reference(disc, frames, random_seed):
    """Interpreter hash log, cached (deterministic per build/disc/input)."""
    st = os.stat(disc)
    key = hashlib.sha1(f'{LAUNCHER_HASH}|{os.path.abspath(disc)}|{st.st_size}|{st.st_mtime_ns}|'
                       f'{frames}|{random_seed}'.encode()).hexdigest()
    path = os.path.join(CACHE, key + '.txt')
    if not os.path.exists(path):
        os.makedirs(CACHE, exist_ok=True)
        tmp = path + f'.{os.getpid()}.{threading.get_ident()}'
        hashrun(disc, frames, tmp, ['--interpreter'], random_seed)
        if os.path.exists(tmp): os.replace(tmp, path)
    return path

def compare(disc, frames, lib, random_seed=None):
    """Interpreter (cache) and recompiled code at the same time -> (result, fallback addresses, AOT share)."""
    fd, h2 = tempfile.mkstemp(prefix='ngl_h_rec_', suffix='.txt'); os.close(fd)
    try:
        with cf.ThreadPoolExecutor(2) as ex:
            ref = ex.submit(interp_reference, disc, frames, random_seed)
            rec = ex.submit(hashrun, disc, frames, h2, ['--recomp', lib], random_seed)
            log = rec.result(); h1 = ref.result()
        A = open(h1).read().split('\n'); B = open(h2).read().split('\n')
    finally:
        if os.path.exists(h2): os.remove(h2)
    fb = [l for l in log.splitlines() if 'fallback addresses' in l]
    nfb = int(fb[-1].split(', ')[-1].split()[0]) if fb else -1
    nat = fb[-1].split(', ')[2].split('%')[0] if fb else '?'
    diff = sum(1 for x, y in zip(A, B) if x != y)
    ok = diff == 0 and len(A) == len(B)
    return ('bit-exact' if ok else f'{diff} frames differ'), nfb, nat

def check(disc, frames, coverage, seeds, mem_gb):
    """Translates a game and compares it with the interpreter -> (AOT share, result, coverage)."""
    env = dict(os.environ)
    if mem_gb: env['NGL_MEM_GB'] = f'{mem_gb:.1f}'
    r = subprocess.run([sys.executable, '-I', os.path.join(ROOT, 'tools/recomp_ngcd.py'), disc,
                        '--profile-build', '--frames', str(frames), '--passes', '3'], capture_output=True, text=True,
                       timeout=3600, env=env)
    lib = [l.split('Done: ')[1] for l in r.stdout.splitlines() if l.startswith('Done: ')]
    native = [l for l in r.stdout.splitlines() if 'cycles AOT' in l]
    nat = native[-1].split(', ')[2].split('%')[0] if native else '-'
    if not (lib and os.path.exists(lib[0])):
        return nat, 'error (translation)', '-'
    res, _, _ = compare(disc, frames, lib[0])
    cov = '-'
    if coverage:
        results = [compare(disc, coverage, lib[0], random_seed=s) for s in seeds]
        bad = [f'S{s}: {c[0]}' for s, c in zip(seeds, results) if c[0] != 'bit-exact']
        maxfb = max(c[1] for c in results)
        minnat = min((float(c[2]) for c in results if c[2] != '?'), default=0.0)
        cov = ('bit-exact' if not bad else '; '.join(bad)) + f' ({len(seeds)} seeds), ' \
              f'max. {maxfb} fallback addresses' + ('' if minnat >= 100.0 else f', min. {minnat:.2f} % AOT')
    return nat, res, cov

def main():
    ap = argparse.ArgumentParser(); ap.add_argument('dir'); ap.add_argument('report')
    ap.add_argument('--frames', type=int, default=2400); ap.add_argument('--resume', action='store_true')
    ap.add_argument('--coverage', type=int, default=0, metavar='N', help='coverage test with N frames of random input')
    ap.add_argument('--seeds', default='1', help='seeds for the coverage test, e.g. 1,2,3,4')
    ap.add_argument('--jobs', type=int, default=1, help='games at once')
    a = ap.parse_args()
    seeds = [int(x) for x in a.seeds.split(',') if x]
    mem_total = float(os.environ.get('NGL_MEM_GB', '0') or 0)
    mem_gb = mem_total / a.jobs if mem_total else 0
    rows = {}
    if a.resume and os.path.exists(a.report):
        for line in open(a.report).read().splitlines()[2:]:
            cells = [c.strip() for c in line.strip('|').split('|')]
            if len(cells) == 5: rows[cells[0]] = tuple(cells)
            elif len(cells) == 4: rows[cells[0]] = (cells[0], cells[1], cells[2], '-', cells[3])
    # .neo collections keep their games in sub folders (genres)
    found = glob.glob(os.path.join(a.dir, '*.chd')) + glob.glob(os.path.join(a.dir, '*.zip')) + \
        glob.glob(os.path.join(a.dir, '**', '*.neo'), recursive=True)
    todo = [d for d in sorted(found) if os.path.basename(d)[:-4] not in rows]
    lock = threading.Lock()

    def write_report():
        with open(a.report + '.tmp', 'w') as f:
            f.write('| Game | AOT share | Compared with interpreter | Random input (untrained) | Time |\n'
                    '|---|---|---|---|---|\n')
            for name in sorted(rows): f.write('| ' + ' | '.join(rows[name]) + ' |\n')
        os.replace(a.report + '.tmp', a.report)

    def one(disc):
        name = os.path.basename(disc)[:-4]
        t0 = time.time()
        try:
            nat, res, cov = check(disc, a.frames, a.coverage, seeds, mem_gb)
        except subprocess.TimeoutExpired as e:
            nat, res, cov = '-', f'timeout ({os.path.basename(str(e.cmd[0]))})', '-'
        except Exception as e:                   # one game must not end the run
            nat, res, cov = '-', f'error ({type(e).__name__})', '-'
        row = (name, nat, res, cov, f'{time.time() - t0:.0f}s')
        with lock:
            rows[name] = row
            print(f'{name[:45]:45s} AOT {nat:>7s}%  {res}  random: {cov}  ({row[4]})', flush=True)
            write_report()

    t_all = time.time()
    with cf.ThreadPoolExecutor(max(1, a.jobs)) as ex:
        list(ex.map(one, todo))
    print(f'Done: {len(todo)} games in {time.time() - t_all:.0f}s', flush=True)

if __name__ == '__main__':
    main()
