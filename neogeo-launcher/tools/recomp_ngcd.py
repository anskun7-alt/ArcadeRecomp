#!/usr/bin/env python3
"""Static recompilation of a Neo Geo game (local, from the user's own disc or cartridge set).

  recomp_ngcd.py <disc.chd|disc.cue|set.zip|game.neo> [--work DIR] [--frames N] [--passes K] [--jobs J]

Default: translate both CPUs directly from the media.

Developer mode (--profile-build with NGL_REFERENCE_CPUS=ON):
       1) profile run in the interpreter (loaded program files + load addresses)
       2) per program file at its load address: 68k -> C (m68krecomp)
       3) build the translation as a game library (.so)
       4) run again with the library; collect interpreter entries and translate them
          too (feedback) until no new ones appear.

  --learn: no new training run; translate the existing profiles plus learned.txt (collected by
           the launcher during normal play), check briefly and replace game.so atomically.
           A full run also includes learned.txt, so nothing learned is lost.
  --split-writable: separate disjoint spans of writable 68000 code for finer invalidation.
  --media-only: build directly from CD or cartridge media without running the game or using profiles.
Everything generated is derived from copyrighted code: it stays local.
"""
import argparse, os, re, subprocess, sys, struct, threading, concurrent.futures as cf

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# Windows package: the .exe files, tools/ (this script), tcc/ (TinyCC) and the headers all in one folder.
# Generated code is built there with TinyCC as a DLL that gets the launcher's addresses at load time
# (-DNGL_HOST_TABLE, src/rt/ngl_host.h).
WIN = os.name == 'nt'
EXE = '.exe' if WIN else ''
# programs: source tree build/cmake; Windows package ROOT; installed (share/neogeo-launcher/tools): ../../bin
# ArcadeRecomp: the launcher that started this script names itself (NGL_LAUNCHER_EXE), whatever its file is called
# (the package's is arcade-launcher.exe; looking only for "neogeo-launcher" made every translation fail there).
_NAMES = ('neogeo-launcher', 'arcade-launcher')
def _launcher_in(d):
    for n in _NAMES:
        p = os.path.join(d, n + EXE)
        if os.path.exists(p): return p
    return None
def _own_launcher():
    p = os.environ.get('NGL_LAUNCHER_EXE')
    return p if p and os.path.isfile(p) else None
def _bin_dir():
    if os.environ.get('NGL_BIN_DIR'): return os.environ['NGL_BIN_DIR']
    if _own_launcher(): return os.path.dirname(os.path.abspath(_own_launcher()))
    for d in (os.path.join(ROOT, 'build/cmake'), ROOT, os.path.normpath(os.path.join(ROOT, '..', '..', 'bin'))):
        if _launcher_in(d): return d
    return os.path.normpath(os.path.join(ROOT, '..', '..', 'bin'))
BIN = _bin_dir()
LAUNCHER = _own_launcher() or _launcher_in(BIN) or os.path.join(BIN, 'neogeo-launcher' + EXE)
WAIT_FLAGS = []                                  # -DNGL_WAIT_... of the set (main)
RECOMP = os.path.join(BIN, 'm68krecomp' + EXE)
# ccache: do not recompile unchanged generated C files (same object files, just faster); NGL_NO_CCACHE=1
# disables it
import shutil as _sh


import functools as _ft


@_ft.lru_cache(maxsize=None)
def is_cartridge(path):
    """.neo files and cartridge set ZIPs; a ZIP holding a CUE sheet or ISO image is a CD (disc.c)."""
    low = path.lower()
    if low.endswith('.neo'):
        return True
    if not low.endswith('.zip'):
        return False
    import zipfile
    try:
        with zipfile.ZipFile(path) as z:
            return not any(n.lower().endswith(('.cue', '.iso')) for n in z.namelist())
    except (OSError, zipfile.BadZipFile):
        return True
if WIN:
    CC = [os.path.join(ROOT, 'tcc', 'tcc.exe')]
    # ArcadeRecomp: NGL_CC=gcc builds the game library with an optimising compiler instead of TinyCC
    # (NGL_CC_OPT, default -O1 as on Linux). Slower to build, faster to run.
    OPT_CC = os.environ.get('NGL_CC')
    if OPT_CC: CC = [OPT_CC]
    try:   # a crashing helper must end with an error code, not wait for a click on a Windows error dialog
        import ctypes   # (inherited by every program started from here)
        ctypes.windll.kernel32.SetErrorMode(0x0001 | 0x0002 | 0x8000)   # FAILCRITICALERRORS|NOGPFAULTERRORBOX|NOOPENFILEERRORBOX
    except Exception:
        pass
else:
    CC = ['ccache', 'cc'] if _sh.which('ccache') and not os.environ.get('NGL_NO_CCACHE') else ['cc']
try:                              # older translators do not know --xref
    HAS_XREF = b'--xref' in open(RECOMP, 'rb').read()
    HAS_CALLEE = b'--callee' in open(RECOMP, 'rb').read()
    HAS_PATCHED = b'--patched-list' in open(RECOMP, 'rb').read()
except OSError:
    HAS_XREF = HAS_CALLEE = HAS_PATCHED = False
PRESSES = ['700:s', '900:s', '1000:a', '1100:s', '1200:a', '1400:a', '1600:a', '2000:a', '2400:s']

def run_launcher(a, frames, extra, seed=None):
    """Training run: key script, or random input reproducible via seed (NGL_RANDOM_INPUT)."""
    cmd = [LAUNCHER, a.disc, *a.board_args, '--no-card', '--headless', str(frames)]
    if '--recomp' not in extra: cmd.append('--interpreter')
    env = None
    if seed is None:
        for p in PRESSES: cmd += ['--press', p]
    else:
        env = dict(os.environ, NGL_RANDOM_INPUT=str(seed))
    cmd += extra
    return run_tail(cmd, env=env)

def run_tail(cmd, env=None, timeout=None, limit=1 << 20):
    """Starts cmd with stderr into a temporary file; returns only the tail (max. limit bytes).
    Prevents endless launcher output from filling memory (OOM)."""
    import tempfile
    with tempfile.TemporaryFile() as f:
        subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=f, env=env, timeout=timeout)
        size = f.seek(0, 2)
        f.seek(max(0, size - limit))
        return f.read().decode('utf-8', 'replace')

RAMCODE = set()                   # (pc, hash) of code copied into work RAM at runtime (RAM modules)

def parse_profile(path):
    loads, misses = {}, set()
    if not os.path.exists(path): return loads, misses
    for line in open(path):
        f = line.split()
        if not f: continue
        if f[0] == 'RAMCODE':
            RAMCODE.add((int(f[1], 16), f[2]))
            continue
        if f[0] == 'LOAD':
            name, off, size, h = f[1], int(f[2], 16), int(f[3], 16), f[4]
            loads[(name, off, h)] = size
        elif f[0] == 'MISS':
            misses.add(int(f[1], 16))
    return loads, misses

def module_entries(data, base, misses):
    ents = set()
    size = len(data)
    if base == 0 and size >= 0x140:             # vector table + header entries
        for v in range(2, 64):
            t = struct.unpack_from('>I', data, v * 4)[0]
            if t < size and not t & 1: ents.add(t)
        for a in (0x122, 0x128, 0x12E, 0x134, 0x13A): ents.add(a)
    for m in misses:
        if base <= m < base + size and not m & 1: ents.add(m)
    return sorted(ents)

MAX_SRC = 16 * 1000 * 1000        # bytes per generated C file (gcc -O1: ~1.1 GB memory)
GCC_MEM_FACTOR = 70               # measured: 22 MB of source -> 1.6 GB max. RSS

def mem_jobs(srcs, jobs):
    """Limit parallel compilers so that they fit into free memory (OOM protection).
    NGL_MEM_GB overrides the available memory (e.g. with MemoryMax of a service)."""
    try:
        if 'NGL_MEM_GB' in os.environ:
            avail = float(os.environ['NGL_MEM_GB']) * 1e9
        elif sys.platform == 'darwin':
            # macOS: no /proc; free + inactive pages from vm_stat approximate MemAvailable
            # (the page size is 16384 on Apple Silicon, 4096 on Intel - read it from the header)
            out = subprocess.check_output(['vm_stat'], text=True)
            m = re.search(r'page size of (\d+) bytes', out)
            psize = int(m.group(1)) if m else 4096
            kv = {l.split(':')[0].strip(): int(l.split(':')[1].strip().rstrip('.'))
                  for l in out.splitlines() if ':' in l and l.split(':')[1].strip().rstrip('.').isdigit()}
            avail = (kv.get('Pages free', 0) + kv.get('Pages inactive', 0)) * psize
        else:
            avail = next(int(l.split()[1]) * 1024 for l in open('/proc/meminfo') if l.startswith('MemAvailable:'))
        if WIN: return jobs        # TinyCC needs little memory
    except Exception:
        return jobs
    big = max((os.path.getsize(s) for s in srcs if os.path.exists(s)), default=1)
    return max(1, min(jobs, int(avail * 0.7 // (big * GCC_MEM_FACTOR))))

def run_tool(cmd):
    try:
        return subprocess.run(cmd, capture_output=True, text=True, errors='replace')
    except OSError as exc:
        raise SystemExit(f'cannot run {cmd[0]}: {exc.strerror or exc}')

def fail_tool(label, result):
    output = '\n'.join(part.strip() for part in (result.stdout, result.stderr) if part.strip())
    lines = [line.strip() for line in output.splitlines() if line.strip()]
    # Keep a useful last line for the library's Error row and retain the full diagnostic above it.
    cause = lines[-1] if lines else f'exit code {result.returncode:#x}'
    for line in lines:
        detail = re.search(r'\b(?:fatal )?error:|\bcannot find\b|\bundefined reference\b', line, re.I)
        if detail:
            cause = line[detail.start():]
            break
    summary = f'{label}: {cause[:300]}'
    raise SystemExit(f'{output}\n{summary}' if output else summary)

def z80_table(a, work):
    """The static Z80 translation table (tools/recomp_z80.py), built from the media alone into
    gen/z80_game.c; the game library exports it as ngl_z80_game. Cartridges: the M1 ROM. Neo Geo
    CD: every *.Z80 file of the disc."""
    import importlib.util, tempfile
    from pathlib import Path
    gen = os.path.join(work, 'gen'); os.makedirs(gen, exist_ok=True)
    out = os.path.join(gen, 'z80_game.c')
    tool = os.path.join(ROOT, 'tools', 'recomp_z80.py')
    cartridge = is_cartridge(a.disc)
    spec = importlib.util.spec_from_file_location('recomp_z80', tool)
    z80 = importlib.util.module_from_spec(spec); spec.loader.exec_module(z80)
    with tempfile.TemporaryDirectory(prefix='z80-', dir=work) as temporary:
        if cartridge:
            m1 = Path(temporary) / 'm1.bin'
            result = run_tool([LAUNCHER, a.disc, *a.board_args, '--extract-z80-program', str(m1)])
            if result.returncode:
                fail_tool('could not extract the Z80 program', result)
            print('[z80] static translation table ...', flush=True)
            z80.generate_game(m1.read_bytes(), Path(out + '.new'))
        else:
            result = run_tool([LAUNCHER, a.disc, '--list-disc-files'])
            if result.returncode:
                fail_tool('could not list the disc files', result)
            names = [line.split()[0] for line in result.stdout.splitlines()
                     if line.split() and line.split()[0].upper().endswith('.Z80')]
            files = []
            for name in names:
                path = Path(temporary) / 'z80.bin'
                result = run_tool([LAUNCHER, a.disc, '--extract-disc-file', name, str(path)])
                if result.returncode:
                    fail_tool(f'could not extract {name}', result)
                files.append(path.read_bytes())
            if not files:
                Path(out).unlink(missing_ok=True)  # discard any stale driver from an older build
                return
            print(f'[z80] static translation table ({len(files)} Z80 file(s)) ...', flush=True)
            z80.generate_cd(files, Path(out + '.new'))
    os.replace(out + '.new', out)

def limits_table(game):
    """The game's own limits that can be moved while it runs (tools/limits/README.txt), for a game that has a
    table: its lines as (module, "ADDRESS KIND GROUP"), the table's signature, and its cells (@camera, @hold; recomp_rt.h).
    Without one: [], 0, []."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'limits', game + '.txt')
    try:
        with open(path, 'rb') as f: data = f.read().replace(b'\r', b'')
    except OSError:
        return [], 0, []
    lines, cells = [], [0] * 6
    for line in data.decode('utf-8').splitlines():
        words = line.split('#')[0].split()
        if not words: continue
        if words[0] == '@camera' and len(words) == 3: cells[0:2] = [int(w, 16) for w in words[1:]]; continue
        if words[0] == '@hold' and len(words) == 5: cells[2:6] = [int(w, 16) for w in words[1:]]; continue
        if len(words) != (4 if words[1:2] in (['m'], ['n']) else 3): raise ValueError(f'{os.path.basename(path)}: {line}')
        module, _, address = words[0].rpartition(':')
        lines.append((module or 'PROM', ' '.join([address] + words[1:])))
    return lines, int(media_checksum(data), 16), cells

told = -1
def progress(work, done):
    """How far it is, 0 to 100: the launcher reads it once a second. Never a reason to stop."""
    global told
    if int(done) == told: return
    told = int(done)
    try:
        with open(os.path.join(work, 'progress.txt'), 'w') as f: f.write(str(told))
    except OSError: pass

class Slowly:
    """For a step whose length nobody knows beforehand: it comes closer to its end, more slowly all the time."""
    def __init__(self, work, start, end, half):
        self.work, self.start, self.end, self.half, self.over = work, start, end, half, threading.Event()
    def __enter__(self):
        def go():
            t = 0.0
            while True:
                progress(self.work, self.start + (self.end - self.start) * (1 - 0.5 ** (t / self.half)))
                if self.over.wait(0.5): return
                t += 0.5
        self.thread = threading.Thread(target=go, daemon=True); self.thread.start()
    def __exit__(self, *_):
        self.over.set(); self.thread.join()

def build(work, mods, jobs, generation=3, callbacks=False, limits=0, cells=()):
    gen = os.path.join(work, 'gen')
    srcs = []
    for i, m in enumerate(mods):
        srcs += [os.path.join(gen, f'm{i}', f) for f in sorted(os.listdir(os.path.join(gen, f'm{i}'))) if f.endswith('.c')]
    z80_source = os.path.join(gen, 'z80_game.c')
    if os.path.exists(z80_source):
        srcs.append(z80_source)
    if callbacks:
        for i in range(len(mods)):
            header = os.path.join(gen, f'm{i}', f'm{i}_recomp_common.h')
            with open(header) as source:
                if '#define NGL_CALLBACK_ABI 6' not in source.read().splitlines():
                    raise ValueError('Use m68krecomp built with NGL_STATIC_CALLBACKS')
        generation = 6
    with open(os.path.join(gen, 'modules.c'), 'w') as f:
        f.write('/* Generated - do not commit */\n#include "recomp_rt.h"\n')
        for i, _ in enumerate(mods):
            f.write(f'extern const ng_func_entry_t m{i}_ng_recomp_table[]; extern const size_t m{i}_ng_recomp_count;\n')
            if callbacks:
                f.write(f'extern const ngl_callback_edge_t m{i}_callback_edges[]; extern const size_t m{i}_callback_count;\n')
        f.write('const ngl_module_t ngl_modules[] = {\n')
        for i, m in enumerate(mods):
            edges = f', m{i}_callback_edges, &m{i}_callback_count' if callbacks else ''
            f.write(f'  {{"{m["name"]}", 0x{m["base"]:06x}, 0x{m["size"]:x}, 0x{m["hash"]}u, m{i}_ng_recomp_table, &m{i}_ng_recomp_count{edges}}},\n')
        f.write('};\nconst int ngl_nmodules = %d;\n' % len(mods))
        if not callbacks:
            f.write('const int ngl_ram_ops = %d;\n' % stub_opcodes(mods))
        f.write('const int ngl_lib_generation = %d;\n' % generation)
        if limits: f.write('int ngl_limits[8]; const unsigned ngl_limits_table = 0x%08xu;\nconst unsigned ngl_limits_cells[6] = { %s };\n' % (limits, ', '.join('0x%x' % c for c in cells)))
        if WIN:   # host table and name lookup for the DLL (rt/ngl_host.h)
            f.write('#include "ngl_host_impl.h"\n')
            for i, m in enumerate(mods):   # code bytes exist for RAM modules only (m68krecomp --ram)
                f.write(f'extern const uint32_t m{i}_ng_code_ranges[][2]; extern const size_t m{i}_ng_code_nranges;\n')
                if 'ram' in m: f.write(f'extern const uint8_t m{i}_ng_code_bytes[];\n')
            if os.path.exists(z80_source):
                f.write('#include "z80_game.h"\nextern const Z80GameTable ngl_z80_game;\n')
            f.write('static const ngl_sym_t ngl_syms[] = {\n  {"ngl_modules", ngl_modules}, {"ngl_nmodules", &ngl_nmodules},\n'
                    + ('' if callbacks else '  {"ngl_ram_ops", &ngl_ram_ops},')
                    + ' {"ngl_lib_generation", &ngl_lib_generation},\n'
                    + ('  {"ngl_limits", ngl_limits}, {"ngl_limits_table", &ngl_limits_table}, {"ngl_limits_cells", ngl_limits_cells},\n' if limits else ''))
            if os.path.exists(z80_source):
                f.write('  {"ngl_z80_game", &ngl_z80_game},\n')
            for i, m in enumerate(mods):
                f.write(f'  {{"m{i}_ng_code_ranges", m{i}_ng_code_ranges}}, {{"m{i}_ng_code_nranges", &m{i}_ng_code_nranges}},\n')
                if 'ram' in m: f.write(f'  {{"m{i}_ng_code_bytes", m{i}_ng_code_bytes}},\n')
            f.write('};\nNGL_EXPORT const void *ngl_lookup(const char *n)\n{\n'
                    '    for (size_t i = 0; i < sizeof ngl_syms / sizeof ngl_syms[0]; i++)\n'
                    '        if (!strcmp(ngl_syms[i].name, n)) return ngl_syms[i].addr;\n    return 0;\n}\n')
    srcs.append(os.path.join(gen, 'modules.c'))
    inc = ['-I', os.path.join(ROOT, 'src/rt'), '-I', os.path.join(ROOT, 'third_party/neogeorecomp/include'),
           '-I', os.path.join(ROOT, 'src')]
    hdr_time = max(os.path.getmtime(os.path.join(ROOT, h)) for h in
                   ('src/rt/neogeorecomp/bus.h', 'third_party/neogeorecomp/include/neogeorecomp/cpu.h', 'src/recomp_rt.h'))
    wf = os.path.join(work, 'wait.txt')         # objects built with other wait states are rebuilt
    if not os.path.exists(wf) or open(wf).read() != ' '.join(WAIT_FLAGS):
        hdr_time = float('inf')
    def cc(src):
        obj = src[:-2] + '.o'
        if os.path.exists(obj) and os.path.getmtime(obj) > max(os.path.getmtime(src), hdr_time): return obj
        flags = (['-w', '-DNGL_HOST_TABLE'] if WIN else ['-O1', '-pipe', '-fPIC', '-w']) + WAIT_FLAGS
        if WIN and OPT_CC: flags += [os.environ.get('NGL_CC_OPT', '-O1'), '-pipe']
        if callbacks:
            flags.append('-DNGL_STATIC_CALLBACKS')
        for attempt in range(3):
            if attempt == 2: serial.acquire()   # last try: one retrying compiler at a time
            try:
                r = run_tool(CC + flags + ['-c', src, '-o', obj] + inc)
            finally:
                if attempt == 2: serial.release()
            # a compiler that crashed (no message, or an exception code as exit status) is tried again;
            # a real error in the source is reported at once
            crashed = r.returncode and (not r.stderr.strip() or r.returncode < 0 or r.returncode >= 0xC0000000)
            if not crashed: break
            print(f'    compiler crashed on {os.path.basename(src)} (exit {r.returncode:#x}), retrying', flush=True)
        if r.returncode:
            fail_tool(f'compiler error in {os.path.basename(src)}', r)
        return obj
    jobs = mem_jobs(srcs, jobs)
    serial = threading.Semaphore(1)
    sizes = [os.path.getsize(s) + 20000 for s in srcs]
    made, counting = [0], threading.Lock()
    def one(i):
        obj = cc(srcs[i])
        with counting:
            made[0] += sizes[i]
            progress(work, 78 + 19 * made[0] / sum(sizes))
        return obj
    with cf.ThreadPoolExecutor(jobs) as ex: objs = list(ex.map(one, range(len(srcs))))
    with open(wf, 'w') as f: f.write(' '.join(WAIT_FLAGS))
    lib = os.path.join(work, 'game.so')
    tmp = lib + '.new'               # replace atomically: a running launcher has game.so mapped
    if WIN:
        # Windows limits a command line to 32767 characters; big games have thousands of object files, so
        # TinyCC reads the list from a response file (forward slashes: backslashes would be escapes there)
        rsp = os.path.join(gen, 'objects.rsp')
        with open(rsp, 'w') as f:
            for o in objs: f.write('"' + o.replace('\\', '/') + '"\n')
        r = run_tool(CC + ['-shared', '-o', tmp, '@' + rsp])
    else:
        # macOS: ld requires every symbol at link time; a plugin resolved from the dlopen()ing host
        # (the launcher exports the runtime symbols) needs -undefined dynamic_lookup
        darwin = ['-undefined', 'dynamic_lookup'] if sys.platform == 'darwin' else []
        r = run_tool(['cc', '-shared', '-o', tmp] + darwin + objs)
    if r.returncode:
        fail_tool('linker error', r)
    if not WIN:
        sys.stdout.write(r.stdout)
        sys.stderr.write(r.stderr)
    for attempt in range(360):           # Windows: a running game keeps game.so loaded; wait until it ends
        try:
            os.replace(tmp, lib); break
        except PermissionError:
            if attempt == 359: raise
            import time; time.sleep(5)
    try: os.remove(lib + '.load_error')   # the game's note that an earlier library could not be loaded
    except OSError: pass
    with open(os.path.join(work, 'generation.txt'), 'w') as f: f.write(f'{generation}\n' + (f'limits {limits:08x}\n' if limits else ''))
    return lib

# Generation of the translation rules. Raise it when a translator or driver change makes existing game
# libraries worth rebuilding; the launcher rebuilds older libraries in the background (NGL_LIB_GENERATION
# in src/recomp_rt.h must match). 1: libraries without generation.txt; 2: 68000 strict from media alone (0.19);
# 3: operand-only pointer scan entries are weak (0.19).
# 4: media-only libraries with static Z80 tables and no training.
LIB_GENERATION = 4  # Generation 6 is reserved for the isolated Linux callback pilot.

RAM_OPS = {0x4E71: 1, 0x4EF9: 2, 0x4EB9: 4, 0x4E75: 8, 0x4E73: 16}

def stub_opcodes(mods):
    """Stub instructions the program writes as constants (World Heroes $00F2EA: move.w #$4EB9,$60E6(a5) with a5
    a player object; Sengoku 2: move.w #$4EF9,$5814(a5)): MOVE.W #op or MOVE.L #op<<16|x to memory, for nop,
    jmp/jsr abs.L, rts and rte. The strict mode executes these opcodes in RAM directly and only these
    (bit mask 1 nop, 2 jmp, 4 jsr, 8 rts, 16 rte; the targets still need translated entries)."""
    mask = 0
    for m in mods:
        if 'ram' in m: continue
        data = open(m['path'], 'rb').read()
        for at in range(0, len(data) - 4, 2):
            op = data[at] << 8 | data[at + 1]
            if op & 0xF03F in (0x303C, 0x203C) and (op >> 6) & 7 > 1:      # move.w/l #imm,<memory>
                mask |= RAM_OPS.get(data[at + 2] << 8 | data[at + 3], 0)
    return mask

def stored_bytes(mods, path):
    """Bytes the program stores to with MOVE.B/W/L Dn/An/#imm to an absolute address (Cyber-Lip CD $0722C8:
    move.w #$50,$B8E0; World Heroes 2 $2092C4: move.w d0,$10EA0A), as 'address size' lines for
    m68krecomp --patched-list. Returns the path, or None without such stores."""
    out = set()
    for m in mods:
        if 'ram' in m: continue
        data = open(m['path'], 'rb').read()
        for at in range(0, len(data) - 8, 2):
            op = data[at] << 8 | data[at + 1]
            size = {1: 1, 3: 2, 2: 4}.get(op >> 12)
            if not size or op & 0x0FC0 not in (0x03C0, 0x01C0): continue     # destination abs.L / abs.W
            mode, reg = (op >> 3) & 7, op & 7
            if mode in (0, 1): ext = at + 2
            elif mode == 7 and reg == 4: ext = at + 2 + (4 if size == 4 else 2)
            else: continue
            if op & 0x0200: dest = int.from_bytes(data[ext:ext + 4], 'big') & 0xFFFFFF
            else: dest = int.from_bytes(data[ext:ext + 2], 'big', signed=True) & 0xFFFFFF
            if dest < 0x200000 and not (size > 1 and dest & 1): out.add((dest, size))
    if not out: return None
    with open(path, 'w') as f:
        f.write(''.join(f'{d:06x} {n}\n' for d, n in sorted(out)))
    return path

def generate(work, prg, loads, misses, a, tag, ram_modules=()):
    """Generate 68k -> C per program file; returns the module list."""
    mods = []
    for (n, off, h), size in sorted(loads.items(), key=lambda x: (x[0][1], x[0][0])):
        path = os.path.join(prg, f'{n}@{off:06x}_{h}.bin')
        if not os.path.exists(path): continue
        mods.append(dict(name=n, base=off, size=size, hash=h, path=path))
    for pc, h in sorted(RAMCODE) if HAS_XREF and not getattr(a, 'media_only', False) else []:
        path = os.path.join(prg, f'@RAM@100000_{pc:06x}_{h}.bin')
        if os.path.exists(path):
            mods.append(dict(name='@RAM', base=0x100000, size=0x10000, hash='00000000', path=path, ram=pc))
    mods.extend(ram_modules)
    nram = sum(1 for m in mods if 'ram' in m)
    print(f'[2.{tag}] {len(mods) - nram} program module(s), {nram} RAM module(s), {len(misses)} known interpreter entries')
    gen = os.path.join(work, 'gen')
    offline_cart = getattr(a, 'media_only', False) and is_cartridge(a.disc)
    patched = stored_bytes(mods, os.path.join(work, 'patched.txt'))
    moved = getattr(a, 'limits', ([],))[0]
    known = {m['name'] for m in mods if 'ram' not in m}
    if any(module not in known for module, _ in moved): raise ValueError('limits: a module the game does not have')
    for i, m in enumerate(mods):
        progress(work, 45 + 33 * sum(x['size'] for x in mods[:i]) / max(1, sum(x['size'] for x in mods)))
        data = open(m['path'], 'rb').read()
        out = os.path.join(gen, f'm{i}'); os.makedirs(out, exist_ok=True)
        for f in os.listdir(out): os.remove(os.path.join(out, f))
        ents = [m['ram']] if 'ram' in m else module_entries(data, m['base'], misses)
        ef = os.path.join(work, f'entries_m{i}.txt')
        open(ef, 'w').write(''.join(f'{e:06x}\n' for e in ents))
        own = [line for module, line in moved if module == m['name'] and 'ram' not in m]
        lf = os.path.join(work, f'limits_m{i}.txt')
        if own:
            with open(lf, 'w') as f: f.write('\n'.join(own) + '\n')
        nfiles = 8
        split_writable = getattr(a, 'split_writable', False) and (
            'ram' in m or not is_cartridge(a.disc))
        # BANKX...: cartridge banks at an arbitrary base (SMA/PVC) overlap in the P-ROM; with the linear
        # sweep each base would produce ~40 MB of source (also from data) - translate only from entries there
        while True:                          # keep files small: gcc needs ~70x the source size
            for f in os.listdir(out): os.remove(os.path.join(out, f))
            # Pointers from other modules. Banks share the window $200000: a pointer in bank A to $2xxxxx
            # means bank A itself. For BANKX modules (arbitrary base, SMA/PVC) therefore only pointers from
            # modules with another base (kof2000: pointers from BANK2 produced a routine over ~213000
            # instructions of data in BANKX60f800, 72 MB of source)
            xref = [x for md in mods if md is not m and 'ram' not in md
                    and not ((m['name'].startswith('BANKX') or md['name'].startswith('BANKX')) and md['base'] == m['base'])
                    for x in ('--xref', md['path'])][:128] if HAS_XREF else []
            # Code of the other window that calls can enter, for inline parameters behind a call (World Heroes 2:
            # jsr $202194 in the fixed ROM prints the string behind the call). Only an unambiguous module per base.
            if HAS_CALLEE and offline_cart and 'ram' not in m:
                bases = {}
                for md in mods:
                    if md is not m and 'ram' not in md and md['base'] != m['base']:
                        bases.setdefault(md['base'], []).append(md['path'])
                xref += [x for b, ps in sorted(bases.items()) if len(ps) == 1 for x in ('--callee', f'{ps[0]}@{b:x}')]
            if 'ram' in m:
                xref = ['--ram', '--copy-targets'] if m.get('copied') else ['--ram']
            r = subprocess.run([RECOMP, '--raw', m['path'], '--base', hex(m['base']), '--entries', ef,
                                '--prefix', f'm{i}_', '--out', out, '--files', str(nfiles)] + xref + ([] if a.fast else ['--exact'])
                               + (['--split-writable'] if split_writable else [])
                               + (['--limits', lf] if own else [])
                               # RAM code (CD program RAM, copied code): immediates the program overwrites
                               + (['--patched-list', patched] if HAS_PATCHED and patched and
                                  ('ram' in m or not is_cartridge(a.disc)) else [])
                               + (['--block-limit', '512'] if offline_cart and 'ram' not in m else [])
                               + ([] if a.no_sweep or a.fast or m['name'].startswith('BANKX') else ['--sweep']),
                               capture_output=True, text=True)
            if r.returncode:
                fail_tool(f'could not translate {m["name"]}', r)
            sizes = [os.path.getsize(os.path.join(out, f)) for f in os.listdir(out) if f.endswith('.c')]
            if not sizes or max(sizes) <= MAX_SRC or nfiles >= 512: break
            nfiles = min(512, max(nfiles * 2, -(-sum(sizes) // MAX_SRC) + nfiles // 2))
        if nfiles > 8: print(f'    {m["name"]}: {sum(sizes) // 1000000} MB of source, split into {nfiles} files')
        stat = [l for l in r.stderr.splitlines() if 'routines' in l]
        print(f'    {m["name"]}@{m["base"]:06x}: {stat[-1].split("] ")[-1] if stat else r.stderr.strip()[:200]}')
    return mods

def learn(a, work, prg, learned):
    """Incremental translation from what was learned (without a training run)."""
    import glob, shutil
    loads, misses = {}, set()
    for pf in sorted(glob.glob(os.path.join(work, 'profile*.txt'))) + [learned]:
        l, m = parse_profile(pf); loads.update(l); misses |= m
    if not loads: raise SystemExit('no profiles in the work directory - do a full run first')
    mods = generate(work, prg, loads, misses, a, 'L')
    print('[3.L] building game library ...')
    lib = os.path.join(work, 'game.so')
    old = lib + '.alt'
    if os.path.exists(lib): shutil.copy2(lib, old)
    build(work, mods, a.jobs)
    print('[4.L] check run ...')
    log = run_launcher(a, min(a.frames, 1200), ['--recomp', lib])
    ok = any(l.startswith('headless:') for l in log.splitlines())
    if not ok and os.path.exists(old):
        os.replace(old, lib)
        raise SystemExit('check run failed - old library restored:\n' + log[-2000:])
    if os.path.exists(old): os.remove(old)
    print('Done:', lib)

def cd_ram_location(spec):
    match = re.fullmatch(r'([A-Za-z0-9_!$~.-]{1,15})@(?:0[xX])?([0-9a-fA-F]{1,6})', spec)
    if not match:
        raise argparse.ArgumentTypeError('expected a disc filename and hexadecimal address as FILE@ADDRESS')
    return match[1], int(match[2], 16)

def media_checksum(data):
    checksum = 2166136261
    for byte in data:
        checksum = ((checksum ^ byte) * 16777619) & 0xFFFFFFFF
    return f'{checksum:08x}'

WRAM_LO, WRAM_HI = 0x100000, 0x110000

def opcode_offsets(image, high_bytes, size):
    """Filter on the high byte of aligned words before examining candidate instructions."""
    for match in re.finditer(high_bytes, image[:len(image) - size + 1:2] if len(image) >= size else b''):
        yield match.start() * 2


def global_bases(image):
    """Address registers that every lea abs.L / movea.l #imm of the program loads with one work RAM value
    (AODK and World Heroes 2: a6 = $108000, 16 and 13 loads): such a register is a global base."""
    found = {}
    for at in opcode_offsets(image, b"[\x20-\x2e\x41-\x4f]", 6):
        op = int.from_bytes(image[at:at + 2], 'big')
        if op & 0xF1FF in (0x41F9, 0x207C):
            r = (op >> 9) & 7
            v = int.from_bytes(image[at + 2:at + 6], 'big') & 0xFFFFFF
            if r < 7 and WRAM_LO <= v < WRAM_HI: found.setdefault(r, []).append(v)
    # the value of at least 4 loads and 3/4 of all (data decoded as LEA adds a stray value, Sengoku 2 CD)
    bases = {}
    for r, vs in found.items():
        top = max(set(vs), key=vs.count)
        if vs.count(top) >= 4 and 4 * vs.count(top) >= 3 * len(vs): bases[r] = top
    return bases


def ram_code_uses(image, bases):
    """Work RAM addresses that program code jumps into: jsr/jmp abs.L, jsr/jmp d16(An) with a global base An,
    and exception vectors (AODK: level 2 interrupt at $108600)."""
    def w(x): return int.from_bytes(image[x:x + 2], 'big')
    uses = set()
    for v in range(8, 0x100, 4):
        t = int.from_bytes(image[v:v + 4], 'big') & 0xFFFFFF
        if WRAM_LO <= t < WRAM_HI: uses.add(t)
    for at in opcode_offsets(image, b"\x4e", 6):
        op = w(at)
        if op in (0x4EB9, 0x4EF9):
            t = int.from_bytes(image[at + 2:at + 6], 'big') & 0xFFFFFF
            if WRAM_LO <= t < WRAM_HI: uses.add(t)
        elif op & 0xFFF8 in (0x4EA8, 0x4EE8) and (op & 7) in bases:
            disp = w(at + 2); disp -= 0x10000 if disp & 0x8000 else 0
            uses.add(bases[op & 7] + disp)
    return uses

def copied_code(rom):
    """Code that the fixed P-ROM copies into work RAM and then calls (KOF '99, Garou, Metal Slug 3).

    Shape: LEA src(PC),A0 [NOP] LEA dst.L,A1 MOVE.W #n,D0, a loop body closed by DBRA D0, then JSR dst.L.
    The body may service the watchdog and copies one word or long per iteration, either directly or
    through a data register with constant transforms (rotate/shift by an immediate count, EOR/ADD/SUB of
    an immediate, NOT, SWAP). The copy is evaluated on the ROM bytes; anything else is not a match.
    Returns (source offset, RAM address, copied bytes) for each loop."""
    def w(a):
        return int.from_bytes(rom[a:a + 2], 'big') if a + 2 <= len(rom) else -1
    def transform(op, value, bits):
        mask = (1 << bits) - 1
        kind, count = op[0], op[1]
        if kind == 'ror': return ((value >> count) | (value << (bits - count))) & mask
        if kind == 'rol': return ((value << count) | (value >> (bits - count))) & mask
        if kind == 'lsr': return value >> count
        if kind == 'lsl': return (value << count) & mask
        if kind == 'eor': return value ^ count
        if kind == 'add': return (value + count) & mask
        if kind == 'sub': return (value - count) & mask
        if kind == 'not': return value ^ mask
        if kind == 'swap': return ((value >> 16) | (value << 16)) & mask
    found = []
    for at in opcode_offsets(rom, b"\x41", 24):
        if w(at) != 0x41FA:
            continue
        source = at + 2 + struct.unpack('>h', rom[at + 2:at + 4])[0]
        pc = at + 4
        if w(pc) == 0x4E71: pc += 2
        if w(pc) != 0x43F9: continue
        address = int.from_bytes(rom[pc + 2:pc + 6], 'big'); pc += 6
        if w(pc) != 0x303C: continue
        count = w(pc + 2) + 1; pc += 4
        loop, body, size, reg, ok = pc, [], 0, None, True
        while ok and pc < loop + 32:
            op = w(pc)
            if op == 0x51C8 and pc + 2 + struct.unpack('>h', rom[pc + 2:pc + 4])[0] == loop:
                pc += 4; break
            if op == 0x13C0 and rom[pc + 2:pc + 6] == b'\x00\x30\x00\x01': pc += 6; continue   # watchdog
            if op in (0x32D8, 0x22D8) and not size: size = 2 if op == 0x32D8 else 4; pc += 2; body.append(('copy',)); continue
            if (op & 0xF1FF) in (0x3018, 0x2018) and not size:   # move (a0)+,Dk
                size, reg = (2 if op >> 12 == 3 else 4), (op >> 9) & 7; pc += 2; continue
            if reg is not None and op == ((0x3000 if size == 2 else 0x2000) | 0x02C0 | reg):        # move Dk,(a1)+
                body.append(('store',)); pc += 2; reg = -1; continue
            if reg is not None and reg >= 0:
                sz = (op >> 6) & 3
                if (op & 0xF000) == 0xE000 and sz == (1 if size == 2 else 2) and not op & 0x20 and (op & 7) == reg and (op >> 3) & 3 in (1, 3):
                    n = (op >> 9) & 7 or 8
                    body.append((('lsr', 'lsl', 'ror', 'rol')[((op >> 3) & 3 == 3) * 2 + ((op >> 8) & 1)], n)); pc += 2; continue
                imm = {0x0A40: 'eor', 0x0640: 'add', 0x0440: 'sub'} if size == 2 else {0x0A80: 'eor', 0x0680: 'add', 0x0480: 'sub'}
                if (op & 0xFFF8) in imm and (op & 7) == reg:
                    value = w(pc + 2) if size == 2 else int.from_bytes(rom[pc + 2:pc + 6], 'big')
                    body.append((imm[op & 0xFFF8], value)); pc += 2 + size; continue
                if op == (0x4640 if size == 2 else 0x4680) | reg: body.append(('not', 0)); pc += 2; continue
                if op == 0x4840 | reg and size == 4: body.append(('swap', 0)); pc += 2; continue
            ok = False
        if not ok or not size or w(pc) != 0x4EB9 or int.from_bytes(rom[pc + 2:pc + 6], 'big') != address:
            continue
        if not body or body[-1] not in (('copy',), ('store',)) or reg not in (None, -1):
            continue
        length = count * size
        if source & 1 or address & 1 or not 0 <= source <= len(rom) - length or not 0x100000 <= address <= 0x110000 - length:
            continue
        out = bytearray()
        for i in range(count):
            value = int.from_bytes(rom[source + i * size:source + (i + 1) * size], 'big')
            for op in body[:-1]:
                value = transform(op, value, size * 8)
            out += value.to_bytes(size, 'big')
        found.append((source, address, bytes(out)))

    # Recognize the complete loop before searching the source for its delimiter.
    # No guest PC, simulated register file or execution of the copying routine.
    bases = global_bases(rom)

    def displacement(at):
        return int.from_bytes(rom[at:at + 2], 'big', signed=True)

    def lea(at, reg):
        if at < 0: return None
        op = w(at)
        if op == 0x41FA | reg << 9:
            return at + 2 + displacement(at + 2)
        if op == 0x41F9 | reg << 9:
            return int.from_bytes(rom[at + 2:at + 6], 'big') & 0xFFFFFF
        return None

    def sources(at, reg):
        for back in (4, 6):
            if back == 4 and w(at - back) & 0xFF != 0xFA: continue
            value = lea(at - back, reg)
            if value is not None: yield value
        # The source LEA can precede a branch to a shared call site.
        for call in callers.get(at, ()):
            for pos in range(max(0, call - 0x60), call - 2, 2):
                if pos + 6 > call and w(pos) & 0xFF != 0xFA: continue
                value = lea(pos, reg)
                if value is not None: yield value

    def delimiter(pc, z):
        """Return source register, terminating bytes and count to keep from them."""
        x = w(pc) & 7
        if x == z: return None
        move = 0x30D8 | (z << 9) | x
        # MOVE.W (Ax),(Az)+ / CMPI.W #end,(Ax)+ / BNE loop
        if w(pc) == move - 8 and w(pc + 2) == 0x0C58 | x and w(pc + 6) == 0x66F8:
            return x, rom[pc + 4:pc + 6], 2
        # MOVE.W (Ax)+,(Az)+ / compare the word just read or written.
        # A second comparison at (Ax) can require two successive markers.
        if (w(pc) == move and w(pc + 2) in (0x0C68 | x, 0x0C68 | z)
                and w(pc + 6) == 0xFFFE and w(pc + 8) == 0x66F6):
            marker = rom[pc + 4:pc + 6]
            if w(pc + 10) == 0x0C50 | x and w(pc + 14) == 0x66F0:
                marker += rom[pc + 12:pc + 14]
            return x, marker, 2
        # Compare (Ax) and 2(Ax) before the copy. BNE copy / BEQ done / MOVE / BRA loop.
        if (w(pc) == 0x0C50 | x and w(pc + 4) == 0x6608 and w(pc + 6) == 0x0C68 | x
                and w(pc + 10) == 2 and w(pc + 12) == 0x6704 and w(pc + 14) == move
                and w(pc + 16) == 0x60EE):
            return x, rom[pc + 2:pc + 4] + rom[pc + 8:pc + 10], 0
        return None

    callers = {}
    for at in opcode_offsets(rom, b"[\x4e\x61]", 6):
        op = w(at)
        if op == 0x4EB9:
            target = int.from_bytes(rom[at + 2:at + 6], 'big') & 0xFFFFFF
        elif op in (0x6100, 0x4EBA):
            target = at + 2 + displacement(at + 2)
        elif op >> 8 == 0x61:
            target = at + 2 + int.from_bytes(rom[at + 1:at + 2], 'big', signed=True)
        else:
            continue
        if 0 <= target < len(rom) and not target & 1:
            callers.setdefault(target, []).append(at)

    for at in opcode_offsets(rom, b"[\x41-\x4f]", 12):
        op = w(at)
        z = (op >> 9) & 7
        if op & 0xF1FF == 0x41F9:
            address, pc = lea(at, z), at + 6
        elif op & 0xF1F8 == 0x41E8:
            reg = op & 7
            base = next((lea(i, reg) for i in range(at - 2, max(-1, at - 256), -2)
                         if w(i) == 0x41F9 | reg << 9), bases.get(reg))
            if base is None: continue
            address, pc = (base + displacement(at + 2)) & 0xFFFFFF, at + 4
        else:
            continue
        if not WRAM_LO <= address < WRAM_HI or address & 1: continue
        # Two destination LEAs may share the same loop through a forward BRA.S.
        if 0x6002 <= w(pc) <= 0x607E: pc += 2 + (w(pc) & 255)
        shape = delimiter(pc, z)
        if not shape: continue
        x, marker, keep = shape
        for source in sorted(set(sources(at, x))):
            if source & 1 or not 0 <= source < len(rom): continue
            limit = min(len(rom), source + WRAM_HI - address + len(marker) - keep)
            end = rom.find(marker, source, limit)
            while end >= 0 and end & 1:
                end = rom.find(marker, end + 1, limit)
            if end >= 0 and end + keep > source:
                found.append((source, address, rom[source:end + keep]))

    # Code assembled or copied through a pointer register set by LEA dst.L,Az, where an exception
    # vector or a JSR/JMP abs.L uses dst (Xeno Crisis CD, VBlank vector $10A868). Both shapes are read
    # from the program bytes; the run time activates a variant only while its bytes match RAM.
    uses = ram_code_uses(rom, bases)
    for at in opcode_offsets(rom, b"[\x41-\x4f]", 10):
        op = w(at)
        if op & 0xF1FF != 0x41F9: continue
        z = (op >> 9) & 7
        address = lea(at, z)
        if address not in uses or address & 1: continue
        # A straight run of MOVE.L/MOVE.W #imm,(Az)+ ($08888E: move.w #2,$3C000C / rte).
        pc, out = at + 6, bytearray()
        while len(out) < 256:
            if w(pc) == 0x20FC | z << 9: out += rom[pc + 2:pc + 6]; pc += 6
            elif w(pc) == 0x30FC | z << 9: out += rom[pc + 2:pc + 4]; pc += 4
            else: break
        if len(out) >= 2 and address + len(out) <= WRAM_HI:
            found.append((at, address, bytes(out)))
        # An indexed copy table ($0888A6): ADD.W Di,Di / MOVE.W (d8,PC,Di.w),Dc / ADD.W Di,Di /
        # MOVEA.L (d8,PC,Di.w),As / MOVE.W (As)+,(Az)+ / DBRA Dc. The word counts directly precede the
        # long source addresses, which bounds the number of entries.
        for pc in range(at + 6, at + 16, 2):
            i = w(pc) & 7
            c, s = (w(pc + 2) >> 9) & 7, (w(pc + 8) >> 9) & 7
            if (w(pc) != (0xD040 | i << 9 | i) or w(pc + 2) & 0xF1FF != 0x303B or w(pc + 4) & 0xFF00 != i << 12
                    or w(pc + 6) != w(pc) or w(pc + 8) & 0xF1FF != 0x207B or w(pc + 10) & 0xFF00 != i << 12
                    or w(pc + 12) != (0x30D8 | z << 9 | s) or w(pc + 14) != (0x51C8 | c) or w(pc + 16) != 0xFFFC):
                continue
            counts = pc + 4 + int.from_bytes(rom[pc + 5:pc + 6], 'big', signed=True)
            table = pc + 10 + int.from_bytes(rom[pc + 11:pc + 12], 'big', signed=True)
            entries = (table - counts) // 2
            if counts & 1 or not 0 < entries <= 64 or table + 4 * entries > len(rom): break
            for k in range(entries):
                length = 2 * (w(counts + 2 * k) + 1)
                source = int.from_bytes(rom[table + 4 * k:table + 4 * k + 4], 'big')
                if source & 1 or source + length > len(rom) or address + length > WRAM_HI: continue
                found.append((source, address, rom[source:source + length]))
            break

    # Code words stored as constants (Thrash Rally $00A04A: move.w #$4E75,$10E900 = rts, later jsr there).
    # MOVE.W/MOVE.L #imm,abs.L stores into work RAM at an address that a JSR/JMP abs.L or an exception vector
    # uses. Every combination of the stored values is a variant (Sengoku 2 $10D814: jmp with targets
    # stored by move.l #$354F6,$10D816 and others; World Heroes 2 $10E900: rts or nop); the run time
    # activates the variant whose bytes match.
    targets = ram_code_uses(rom, bases)    # AODK: move.w #$4E75,$400(a6) turns the hook at $108400 off
    words, longs = {}, {}
    for i in opcode_offsets(rom, b"[\x20-\x3f]", 10):
        op = w(i)
        size = 2 if op == 0x33FC else 4 if op == 0x23FC else 0
        if size:
            value = rom[i + 2:i + 2 + size]
            dest = int.from_bytes(rom[i + 2 + size:i + 6 + size], 'big') & 0xFFFFFF
        elif op & 0xF1FF in (0x217C, 0x317C) and (op >> 9) & 7 in bases:      # move.l/w #imm,d16(An)
            size = 2 if op & 0xF000 == 0x3000 else 4
            value = rom[i + 2:i + 2 + size]
            disp = int.from_bytes(rom[i + 2 + size:i + 4 + size], 'big', signed=True)
            dest = (bases[(op >> 9) & 7] + disp) & 0xFFFFFF
        else:
            continue
        if 0x100000 <= dest < 0x110000 and not dest & 1:
            (words if size == 2 else longs).setdefault(dest, set()).add(bytes(value))
    # long copies between work RAM cells carry the constants on (Sengoku 2 $00154A: move.l $581A(a5),
    # $5816(a5), the jmp operand, after move.l #$354D6,$581A(a5) elsewhere)
    def cell(mode, reg, at):
        if mode == 7 and reg == 1: return int.from_bytes(rom[at:at + 4], 'big') & 0xFFFFFF, 4
        if mode == 5 and reg in bases: return (bases[reg] + int.from_bytes(rom[at:at + 2], 'big', signed=True)) & 0xFFFFFF, 2
        return None, 0
    moves = []
    for i in opcode_offsets(rom, b"[\x20-\x2f]", 10):
        op = w(i)
        if op & 0xF000 != 0x2000: continue
        src, n = cell((op >> 3) & 7, op & 7, i + 2)
        if src is None: continue
        dst, _ = cell((op >> 6) & 7, (op >> 9) & 7, i + 2 + n)
        if dst is not None and src != dst and 0x100000 <= dst < 0x110000: moves.append((src, dst))
    for _ in range(3):
        for src, dst in moves:
            if src in longs: longs.setdefault(dst, set()).update(longs[src])
    def stub_variants(at, depth=0):
        # instruction by instruction: jsr/jmp abs.L with every stored operand, nop continues, rts/rte end;
        # a long store can also hold the opcode with the operand's high word
        out = []
        opts = set(words.get(at, ())) | {v[:2] for v in longs.get(at, ())}
        for opw in sorted(opts):
            op = int.from_bytes(opw, 'big')
            if op in (0x4E75, 0x4E73):
                out.append(opw)
            elif op == 0x4E71 and depth < 8:
                out += [opw + rest for rest in stub_variants(at + 2, depth + 1)] or [opw]
            elif op in (0x4EB9, 0x4EF9):
                operands = set(longs.get(at + 2, ()))
                operands |= {v[2:] + w2 for v in longs.get(at, ()) if v[:2] == opw for w2 in words.get(at + 4, ())}
                for operand in sorted(operands):
                    if int.from_bytes(operand, 'big') & 1: continue
                    out.append(opw + operand)
        return out[:64]
    for entry in sorted(t for t in targets if t in words or t in longs):
        for k, data in enumerate(stub_variants(entry)):
            found.append((-1 - k, entry, data))
    return found

def build_cart_from_media(a, work, prg):
    from pathlib import Path
    import tempfile

    with tempfile.TemporaryDirectory(prefix='cart-', dir=work) as temporary:
        output = Path(temporary) / 'program.bin'
        result = run_tool([LAUNCHER, a.disc, *a.board_args, '--extract-cart-program', str(output)])
        if result.returncode:
            fail_tool('could not extract cartridge program', result)
        rom = output.read_bytes()

    fixed = rom[:0x100000]
    regions = [('PROM', 0, fixed)]
    for line in result.stdout.splitlines():
        name, offset = line.split()
        start = int(offset, 16)
        regions.append((name, 0x200000, rom[start:start + 0x100000]))
    loads = {}
    for name, address, data in regions:
        checksum = media_checksum(data)
        Path(prg, f'{name}@{address:06x}_{checksum}.bin').write_bytes(data)
        loads[name, address, checksum] = len(data)

    images = [fixed] + [fixed + bytes(0x100000) + data for name, base, data in regions[1:]]
    ram_modules = ram_code_modules(images, prg, '@CARTCOPY@')

    print('[1] Discovering program modules from cartridge media')
    a.limits = limits_table(a.game)
    mods = generate(work, prg, loads, parse_profile(os.path.join(work, 'learned.txt'))[1], a, 'media', ram_modules)
    if a.generate_only:                   # coverage checks read the dispatch tables in gen/
        print('Generated:', os.path.join(work, 'gen')); return
    print('Done:', build(work, mods, a.jobs, LIB_GENERATION, a.static_callbacks, *a.limits[1:]))

def ram_code_modules(images, prg, prefix):
    """Code the program copies or stores into work RAM, as byte-guarded RAM modules. Copies and constant
    stores are searched in each image (cartridge: the fixed ROM, and every bank with the fixed ROM
    visible; CD: the program RAM after the IPL loads)."""
    from pathlib import Path
    copies, known = {}, set()
    for image in images:
        for source, address, data in copied_code(image):
            if (address, data) not in known:
                known.add((address, data))
                copies[source if source >= 0 else source - len(copies), address, len(data)] = data
    ram_modules = []
    for (source, address, size), data in sorted(copies.items()):
        path = Path(prg, f'{prefix}{source & 0xFFFFFF:06x}_{address:06x}.bin')
        path.write_bytes(data)
        ram_modules.append(dict(name='@RAM', base=address, size=size, hash='00000000',
                                path=str(path), ram=address, copied=True))
    return ram_modules

def build_cd_from_media(a, work, prg):
    from pathlib import Path
    import tempfile

    program_types = {'.prg', '.txt', '.arg', '.aix', '.apr', '.a80', '.acm', '.aat', '.axt', '.abj'}
    loads = {}
    ram_modules = []
    with tempfile.TemporaryDirectory(prefix='disc-', dir=work) as temporary:
        output = Path(temporary) / 'data.bin'

        def extract(name):
            result = run_tool([LAUNCHER, a.disc, '--extract-disc-file', name, str(output)])
            if result.returncode:
                fail_tool(f'could not extract {name}', result)
            return output.read_bytes()

        def module_bytes(name, address):
            data = extract(name)
            if address & 1 or address + len(data) > 0x200000:
                raise SystemExit(f'CD module {name} has an unsupported program RAM range')
            return data, media_checksum(data)

        def add(name, address, listed=True):
            if any(n == name and base == address for n, base, _ in loads):
                return None
            if not listed:                      # a scanned entry outside program RAM is not a load
                size = disc_sizes.get(name, 0)
                if not size or address + size > 0x200000:
                    return None
            data, checksum = module_bytes(name, address)
            if any(base == address and c == checksum for _, base, c in loads):
                return None                     # same bytes under another name: one module (run time matches bytes)
            Path(prg, f'{name}@{address:06x}_{checksum}.bin').write_bytes(data)
            loads[name, address, checksum] = len(data)
            return data

        pending = []
        ipl_names = set()
        for line in extract('IPL.TXT')[:4095].decode('ascii', errors='replace').splitlines():
            fields = line.split(',', 2)
            if len(fields) != 3 or Path(fields[0]).suffix.lower() not in program_types:
                continue
            name, _, address_text = fields
            address_match = re.fullmatch(r'\s*(?:0[xX])?([0-9a-fA-F]{1,6})\s*', address_text)
            if not re.fullmatch(r'[A-Za-z0-9_!$~.-]{1,15}', name) or not address_match:
                raise SystemExit('IPL.TXT has an unsupported program load entry')
            data = add(name.upper(), int(address_match[1], 16))
            ipl_names.add(name.upper())
            if data is not None: pending.append((data, int(address_match[1], 16)))

        # Later loads: BIOS load lists ($C00552/$C00564) in the loaded program bytes. An entry is a
        # NUL-terminated name, a bank byte, padding to an even address and a 32-bit offset. Games
        # store names in either case and often leave placeholder bytes ($00/$FF, or '?') that they
        # fill in before the call (Fatal Fury 3 "SW_F0?.PRG"; Samurai Shodown IV "?L_VS.PRG" at
        # $1B9800, J or U by language); a placeholder matches any character of a file on the disc.
        # Every match is translated at the listed offset.
        listing = run_tool([LAUNCHER, a.disc, '--list-disc-files'])
        disc_sizes = {line.split()[0].upper(): int(line.split()[1]) for line in listing.stdout.splitlines()
                      if len(line.split()) == 2 and line.split()[1].isdigit()}
        disc_programs = sorted(n for n in disc_sizes if n.endswith('.PRG'))
        name_char = set(b'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_!$~-')
        # Name bytes the program writes with MOVE.B Dn,abs before the load are placeholders as well
        # (Shinsetsu Samurai Spirits $0578BE: move.b d1,$579B5 picks the last letter of "BOSP000H.PRG")
        written, scanned = set(), []
        while pending:                    # until no new load appears: new files add stores and lists
            for data, data_base in pending:
                for at in range(0, len(data) - 6, 2):
                    op = data[at] << 8 | data[at + 1]
                    if op & 0xFFF8 == 0x13C0:
                        written.add(int.from_bytes(data[at + 2:at + 6], 'big') & 0xFFFFFF)
                    elif op & 0xFFF8 == 0x11C0:
                        written.add(int.from_bytes(data[at + 2:at + 4], 'big', signed=True) & 0xFFFFFF)
                scanned.append((data, data_base))
            new_loads = []
            for data, data_base in scanned:
                for tail in re.finditer(rb'\.PRG\x00', data, re.I):
                    start = tail.start()
                    field = tail.end() + 1
                    field += field & 1
                    if field + 4 > len(data):
                        continue
                    address = int.from_bytes(data[field:field + 4], 'big')
                    if address & 1 or address >= 0x200000:
                        continue
                    for length in range(8, 0, -1):            # the longest name that names a disc file
                        stem = data[start - length:start] if start >= length else b''
                        if (len(stem) != length or (stem[0] not in name_char and stem[0] != 0x3F) or
                                any(c not in name_char and c not in (0x00, 0xFF, 0x3F) for c in stem)):
                            continue
                        first = data_base + start - length
                        pattern = re.compile(''.join(re.escape(chr(c).upper()) if c in name_char and first + k not in written
                                                     else '.' for k, c in enumerate(stem)) + r'\.PRG')
                        found = [n for n in disc_programs if pattern.fullmatch(n)]
                        for name in found:
                            loaded = add(name, address, listed=False)
                            if loaded is not None: new_loads.append((loaded, address))
                        if found:
                            break
            pending = new_loads

        for name, address in dict.fromkeys(a.cd_ram):
            data, checksum = module_bytes(name, address)
            path = Path(prg, f'@CDRAM@{name}@{address:06x}_{checksum}.bin')
            path.write_bytes(data)
            ram_modules.append(dict(name='@RAM', base=address, size=len(data), hash='00000000',
                                    path=str(path), ram=address))

    if not loads:
        raise SystemExit('IPL.TXT contains no supported program modules')
    # Work RAM code of the program (Thrash Rally, World Heroes 2, Sengoku 2): the IPL loads form the image
    image = bytearray(0x200000)
    for (name, address, checksum), size in loads.items():
        if not ipl_names or name in ipl_names:
            image[address:address + size] = Path(prg, f'{name}@{address:06x}_{checksum}.bin').read_bytes()
    ram_modules += ram_code_modules([bytes(image)], prg, '@CDCOPY@')
    print('[1] Discovering program modules from CD media')
    mods = generate(work, prg, loads, parse_profile(os.path.join(work, 'learned.txt'))[1], a, 'media', ram_modules)
    if a.generate_only:                   # coverage checks read the dispatch tables in gen/
        print('Generated:', os.path.join(work, 'gen')); return
    print('Done:', build(work, mods, a.jobs, LIB_GENERATION, a.static_callbacks))

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('disc'); ap.add_argument('--work'); ap.add_argument('--frames', type=int, default=3000)
    ap.add_argument('--passes', type=int, default=3); ap.add_argument('--rebuild-only', action='store_true'); ap.add_argument('--fast', action='store_true', help='without a budget check per instruction (faster, not cycle-exact)'); ap.add_argument('--no-sweep', action='store_true', help='without the linear sweep behind function ends'); ap.add_argument('--jobs', type=int, default=os.cpu_count()); ap.add_argument('--learn', action='store_true', help='only translate what was learned (learned.txt), without a training run')
    ap.add_argument('--train-random', type=int, default=6000, metavar='N',
                    help='additional training with N frames of random input (0 = off)')
    ap.add_argument('--split-writable', action='store_true',
                    help='split disjoint CD and copied RAM code into independent invalidation spans')
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument('--profile-build', action='store_true', help='developer build only: train with reference CPUs')
    mode.add_argument('--media-only', action='store_true',
                    help='build from the CD IPL or cartridge ROM without profiling the game')
    ap.add_argument('--static-callbacks', action='store_true',
                    help='callback pilot, requires a fresh explicit work directory and matching AOT tools')
    ap.add_argument('--generate-only', action='store_true',
                    help='with --media-only: translate to C but do not compile (coverage checks)')
    ap.add_argument('--cd-ram', action='append', type=cd_ram_location, default=[], metavar='FILE@ADDRESS',
                    help='add a byte-guarded CD file copied to a known hexadecimal entry address')
    ap.add_argument('--train-seed', type=int, default=101,
                    help='seed of the random training (deliberately not 1-4 = coverage test)')
    board = ap.add_mutually_exclusive_group()
    board.add_argument('--four-player', dest='board', action='store_const', const='--four-player')
    board.add_argument('--two-player', dest='board', action='store_const', const='--two-player')
    a = ap.parse_args()
    if not (a.profile_build or a.learn or a.rebuild_only):
        a.media_only = True
    if a.static_callbacks and (not a.media_only or a.generate_only or not a.work or
                               os.path.exists(os.path.join(a.work, 'gen'))):
        ap.error('--static-callbacks requires media-only and a fresh --work directory')
    if a.split_writable and (a.fast or a.rebuild_only):
        ap.error('--split-writable requires exact code generation')
    cartridge = is_cartridge(a.disc)
    if a.cd_ram and (not a.media_only or cartridge):
        ap.error('--cd-ram requires a media-only CD build')
    if a.media_only and (a.fast or a.learn or a.rebuild_only):
        ap.error('--media-only requires exact code generation without learning or rebuild-only')
    if a.media_only and a.board and not cartridge:
        ap.error('board selection requires a cartridge image')
    a.board_args = [a.board] if a.board else []
    did = subprocess.run([LAUNCHER, a.disc, *a.board_args, '--print-id'],
                         capture_output=True, text=True, check=True).stdout.strip()
    cache = os.environ.get('XDG_CACHE_HOME') or os.path.join(os.path.expanduser('~'), '.cache')
    a.game = did
    work = a.work or os.path.join(cache, 'neogeo-launcher', 'recomp', did)
    try:
        recompile(a, work)
    finally:
        if not a.work:
            try: os.remove(os.path.join(work, '.running'))
            except FileNotFoundError: pass

def recompile(a, work):
    global WAIT_FLAGS                            # bus wait states of the set (compiled into the library, bus.h)
    w = subprocess.run([LAUNCHER, a.disc, *a.board_args, '--print-wait'], capture_output=True, text=True).stdout.split()
    if len(w) == 3:
        WAIT_FLAGS = [f'-DNGL_WAIT_ROM={int(w[0])}', f'-DNGL_WAIT_PORT={int(w[1])}', f'-DNGL_WAIT_CARD={int(w[2])}']
    prg = os.path.join(work, 'prg'); os.makedirs(prg, exist_ok=True)
    try:   # the lock of whoever started us gets our process id: the library sees whether we still run
        with open(os.path.join(work, '.running'), 'w') as f: f.write(str(os.getpid()))
    except OSError:
        pass
    with Slowly(work, 1, 45, 4): z80_table(a, work)
    if getattr(a, 'media_only', False):
        if is_cartridge(a.disc):
            return build_cart_from_media(a, work, prg)
        return build_cd_from_media(a, work, prg)
    prof = os.path.join(work, 'profile0.txt')
    if a.rebuild_only:   # only rebuild the library from existing generated code
        mods = []
        import ast
        for line in open(os.path.join(work, 'gen', 'modules.c')):
            m = re.match(r'\s*\{"([^"]+)", 0x([0-9a-f]+), 0x([0-9a-f]+), 0x([0-9a-f]+)u', line)
            if m: mods.append(dict(name=m.group(1), base=int(m.group(2), 16), size=int(m.group(3), 16), hash=m.group(4)))
        print('Done:', build(work, mods, a.jobs)); return
    learned = os.path.join(work, 'learned.txt')
    if a.learn:
        return learn(a, work, prg, learned)
    print('[1] profile run (interpreter) ...')
    run_launcher(a, a.frames, ['--profile', prof, '--export-prg', prg])
    loads, misses = parse_profile(prof)
    if a.train_random:   # random training: overlays that are only loaded during free play
        profr = os.path.join(work, 'profile0r.txt')
        run_launcher(a, a.train_random, ['--profile', profr, '--export-prg', prg], seed=a.train_seed)
        lr, mr = parse_profile(profr); loads.update(lr); misses |= mr
    l3, m3 = parse_profile(learned)           # what was learned in game survives every rebuild
    loads.update(l3); misses |= m3
    lib = None
    for p in range(1, a.passes + 1):
        ram_before = len(RAMCODE)
        mods = generate(work, prg, loads, misses, a, p)
        print(f'[3.{p}] building game library ...')
        lib = build(work, mods, a.jobs)
        prof = os.path.join(work, f'profile{p}.txt')
        print(f'[4.{p}] run with recompiled code ...')
        log = run_launcher(a, a.frames, ['--recomp', lib, '--profile', prof, '--export-prg', prg])
        for l in log.splitlines():
            if l.startswith('recomp:'): print('    ' + l)
        l2, m2 = parse_profile(prof)
        if a.train_random:   # random training: misses, RAM code and overlays from free play
            profr = os.path.join(work, f'profile{p}r.txt')
            logr = run_launcher(a, a.train_random, ['--recomp', lib, '--profile', profr, '--export-prg', prg],
                                seed=a.train_seed)
            for l in logr.splitlines():
                if 'cycles AOT' in l: print('    (random) ' + l)
            lr, mr = parse_profile(profr); l2.update(lr); m2 |= mr
        new = {m for m in m2 if any(md['base'] <= m < md['base'] + md['size'] for md in mods if 'ram' not in md)} - misses
        new_loads = l2.keys() - loads.keys()
        new_ram = HAS_XREF and len(RAMCODE) > ram_before
        loads.update(l2)
        if not (new or new_loads or new_ram): break
        misses |= new
    print('Done:', lib)

if __name__ == '__main__':
    main()
