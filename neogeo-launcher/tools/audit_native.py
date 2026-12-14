"""Build and audit one Linux headless replay. Exit 1 for CPU blockers, 2 for missing evidence."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
PRESSES = ['700:s', '900:s', '1000:a', '1100:s', '1200:a', '1400:a', '1600:a', '2000:a', '2400:s']
# Evidence of dependencies, not a proof of absence. Include imports as well as definitions.
RULES = {
    'interpreter': r'\b(?:m68k_execute|m68ki_instruction_jump_table|z80_tick|z80_decode_key)\b',
    'callback_bridge': r'\b(?:ngl_bind_pointer|ngl_bind_branch|ngl_bind_skip|run_callback)\b',
    'ram_dispatch': r'\b(?:ram_stub|ngl_ram_ops)\b',
    'z80_dispatch': r'\b(?:z80_static_lookup|z80_aot_lookup|ngl_z80_game|Z80GameTable)\b',
    'pc_dispatch': r'\b(?:ng_bad_dispatch|recomp_run_to)\b|switch\s*\(\s*CPU\.pc\s*\)',
    'guest_state': r'\b(?:ng_cpu|ngl_ram|ng_pc_hi|z80_t)\b|\bCPU\.',
    'guest_bus': r'\b(?:bus_(?:read|write)|ng_[rw])(?:8|16|32)\b',
    'bios_hle': r'\bhle_(?:boot|instr_hook|aot_instr_hook|frame)\b',
    'guest_timing': r'\b(?:ng_cycles|ng_next_event|NG_INSN|NGL_FW|sound_run_line)\b',
    'video_model': r'\bvideo_(?:line_begin|render_line|log_irq)\b',
    'sound_model': r'\bymfm::ym2610\b',
}
PATTERNS = {name: re.compile(pattern) for name, pattern in RULES.items()}


def inventory(text):
    return {key: match[0] for key, pattern in PATTERNS.items() if (match := pattern.search(text))}


def fingerprint(path):
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def inspect_build(exe, work):
    evidence = {}
    for binary in (exe, work / 'game.so'):
        table = 'full'
        symbols = subprocess.check_output(['nm', '-C', binary], text=True, stderr=subprocess.PIPE)
        if not symbols.strip() and binary.name == 'game.so':
            # TinyCC emits only the dynamic symbol table for shared libraries.
            table = 'dynamic'
            symbols = subprocess.check_output(['nm', '-DC', binary], text=True)
        if not symbols.strip():
            raise ValueError(f'No symbol table in {binary.name}, use unstripped binaries')
        evidence[f'{binary.name} ({table})'] = inventory(symbols)
    generated = {}
    gen = work / 'gen'
    for path in sorted(gen.rglob('*')):
        if path.suffix not in ('.c', '.h'):
            continue
        source = path.read_text(errors='replace')
        for category, pattern in PATTERNS.items():
            if category not in generated and (match := pattern.search(source)):
                line = source.count('\n', 0, match.start()) + 1
                generated[category] = f'{path.relative_to(gen)}:{line} {match[0]}'
    evidence['generated'] = generated
    return evidence


def replay_stats(log):
    fields = {}
    patterns = [
        (r'68000 cycles: AOT (\d+), RAM stubs (\d+), fallback (\d+); fallback steps (\d+)',
         'aot_cycles ram_cycles fallback_cycles fallback_steps'),
        (r'(\d+) simple RAM instructions executed directly', 'ram_instructions'),
        (r'Z80 dispatch: (\d+) instruction attempts, (\d+) instruction calls, (\d+) phase calls',
         'z80_attempts z80_calls z80_phases'),
        (r'(\d+) AOT ticks, (\d+) reference ticks', 'z80_phase_ticks z80_reference_ticks'),
        (r'Z80 native: (\d+) instructions \((\d+) chained\), (\d+) ticks',
         'z80_instructions z80_chained z80_instruction_ticks'),
        (r'headless: (\d+) Frames,', 'frames'),
    ]
    for pattern, names in patterns:
        match = re.search(pattern, log)
        if not match:
            raise ValueError('Missing counters: ' + names)
        fields.update(zip(names.split(), map(int, match.groups())))
    if (fields['z80_phases'] != fields['z80_phase_ticks'] or
            fields['z80_calls'] + fields['z80_chained'] != fields['z80_instructions'] or
            fields['z80_calls'] > fields['z80_attempts']):
        raise ValueError('Inconsistent Z80 counters')
    sites = {}
    trace = r'RAM stub: frame=(\d+) pc=(\w+) op=(\w+) target=(\w+) origin=(\w+) cycles=(\d+)'
    for frame, pc, op, target, origin, cycles in re.findall(trace, log):
        site = sites.setdefault((pc, op, target, origin), dict(pc=pc, opcode=op, target=target,
                                last_block=origin, first_frame=int(frame), calls=0, cycles=0))
        site['cycles'] += int(cycles)
        site['calls'] += 1
    if (sum(s['calls'] for s in sites.values()) != fields['ram_instructions'] or
            sum(s['cycles'] for s in sites.values()) != fields['ram_cycles']):
        raise ValueError('RAM trace does not match counters')
    return fields, list(sites.values())


# These services can remain even after both CPU programs are fully compiled.
ALLOWED = frozenset({'guest_state', 'guest_bus', 'bios_hle', 'guest_timing', 'video_model', 'sound_model'})


def classify(evidence, counters):
    found = {name for section in evidence.values() for name in section}
    reasons = found - ALLOWED
    for key in ('ram_cycles', 'ram_instructions', 'fallback_cycles', 'fallback_steps',
                'z80_attempts', 'z80_calls', 'z80_phases', 'z80_reference_ticks'):
        if counters.get(key):
            reasons.add(key)
    if counters.get('callback_cycles'):
        reasons.add('callback_bridge')
    # Keep the bridge flagged until its control flow has been verified.
    return {'blockers': sorted(reasons), 'allowed_dependencies': sorted(found & ALLOWED)}


def audit(args, report):
    work, media = args.output.resolve(), args.media.resolve()
    exe = args.bin.resolve() / 'neogeo-launcher'
    tool = ROOT / 'tools/recomp_ngcd.py'
    env = {k: v for k, v in os.environ.items() if not k.startswith('NGL_')}
    env.update(NGL_BIN_DIR=str(exe.parent), NGL_NO_CCACHE='1', NGL_MEM_GB='2',
               XDG_CACHE_HOME=str(work / 'cache'), XDG_CONFIG_HOME=str(work / 'config'),
               XDG_DATA_HOME=str(work / 'data'))
    cc = Path(shutil.which('cc') or 'cc').resolve()
    inputs = [media, exe, exe.parent / 'm68krecomp', tool, tool.with_name('recomp_z80.py'), cc]
    report['media'] = media.name
    report['sha256'] = {p.name: fingerprint(p) for p in inputs}
    report['compiler'] = subprocess.check_output([cc, '-v'], stderr=subprocess.STDOUT, text=True).splitlines()[-1]
    report['python'] = sys.version.split()[0]
    extra = ['--static-callbacks'] if args.static_callbacks else []
    if args.static_callbacks:
        env['NGL_TRACE_CALLBACKS'] = '1'
    with (work / 'build.log').open('wb') as out:
        subprocess.run([sys.executable, '-IB', tool, media, *extra, '--media-only', '--jobs', '1', '--work', work],
                       env=env, stdout=out, stderr=out, check=True, timeout=3600)
    lib = work / 'game.so'
    report['sha256']['game.so'] = fingerprint(lib)
    report['generation'] = int((work / 'generation.txt').read_text())
    report['dependencies'] = inspect_build(exe, work)
    report.update(classify(report['dependencies'], {}))
    hashes = work / 'frames.hash'
    env.update(NGL_TRACE_RAM_STUBS='1', NGL_HASHLOG=str(hashes))
    command = [exe, media, '--no-card', '--headless', str(args.frames), '--recomp', lib]
    if args.mvs:
        command.append('--mvs')
    if args.seed is not None:
        env['NGL_RANDOM_INPUT'] = str(args.seed)
    else:
        for press in PRESSES:
            command.extend(['--press', press])
    report['input'] = {'seed': args.seed, 'presses': [] if args.seed is not None else PRESSES,
                       'frames': args.frames, 'mvs_requested': args.mvs}
    path = work / 'replay.log'
    with path.open('wb') as out:
        result = subprocess.run(command, env=env, stdout=out, stderr=out, timeout=3600)
    log = path.read_text(errors='replace')
    report['unresolved'] = re.findall(r'^(?:AOT 68000 stopped:|Z80 strict:).*$', log, re.M)
    result.check_returncode()
    board = re.search(r'headless: board=(MVS|AES|CD)', log)
    if not board:
        raise ValueError('Missing board')
    report['board'] = board[1]
    stats, sites = replay_stats(log)
    if args.static_callbacks:
        match = re.search(r'Static callbacks: (\d+) calls, (\d+) skips, (\d+) tails, (\d+) cycles', log)
        if not match or report['generation'] != 6:
            raise ValueError('Missing callback pilot evidence')
        calls, skips, tails, cycles = map(int, match.groups())
        trace = re.findall(r'Callback pc=\w+ target=\w+ writers=\S+ cycles=(\d+)', log)
        if len(trace) != calls + skips + tails or sum(map(int, trace)) != cycles:
            raise ValueError('Inconsistent callback trace')
        targets = re.search(r'Callback targets: (\d+) literal, (\d+) table, (\d+) linked, (\d+) deferred, (\d+) mapping checks', log)
        if not targets:
            raise ValueError('Missing callback target evidence')
        literal, table, linked, deferred, checks = map(int, targets.groups())
        if literal + table != calls + tails or linked + deferred != calls + tails:
            raise ValueError('Inconsistent callback target counters')
        stats.update(callback_literal=literal, callback_table=table, callback_linked=linked,
                     callback_deferred=deferred, callback_checks=checks)
        stats.update(callback_calls=calls, callback_skips=skips, callback_tails=tails, callback_cycles=cycles)
    report.update(counters=stats, ram_sites=sites, **classify(report['dependencies'], stats))
    if stats['frames'] != args.frames or len(hashes.read_bytes().splitlines()) != args.frames:
        raise ValueError('Incomplete replay')
    report['sha256']['frames.hash'] = fingerprint(hashes)
    if args.reference:
        report['reference_sha256'] = fingerprint(args.reference)
        if report['reference_sha256'] != report['sha256']['frames.hash']:
            raise ValueError('Replay differs from reference')
    # A clean inventory cannot establish the absence of unseen dynamic paths.
    report['status'] = 'blocked' if report['blockers'] else 'unproven'
    return 1 if report['blockers'] else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path)
    parser.add_argument('output', type=Path, help='new local directory for generated files and report.json')
    parser.add_argument('--bin', type=Path, default=ROOT / 'build/appimage')
    parser.add_argument('--frames', type=int, default=3000)
    parser.add_argument('--seed', type=int)
    parser.add_argument('--static-callbacks', action='store_true', help='use Linux callback pilot tools')
    parser.add_argument('--mvs', action='store_true')
    parser.add_argument('--reference', type=Path, help='expected frame hash log')
    args = parser.parse_args()
    if args.frames < 1 or args.seed is not None and not 0 < args.seed < 2**32:
        parser.error('expected positive frames and a nonzero 32-bit seed')
    args.output.mkdir(parents=True, exist_ok=False)
    report = {'schema': 2, 'status': 'incomplete'}
    try:
        code = audit(args, report)
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        report['error'] = str(exc)
        code = 2
    path = args.output / 'report.json'
    path.write_text(json.dumps(report, indent=2, sort_keys=True) + '\n')
    print(path, report['status'], report.get('error', ''))
    return code


if __name__ == '__main__':
    sys.exit(main())

