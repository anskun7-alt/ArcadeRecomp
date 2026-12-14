#!/usr/bin/env python3
"""Save state round trip check (headless).

Run A plays FRAMES frames with reproducible random input and saves a state after AT frames. Run B loads that
state and plays to the same end. From frame AT on, both runs must be bit-identical: the per-frame RAM/VRAM/Z80
hashes (NGL_HASHLOG) and the sound output (the WAV of B must equal the end of A's WAV).

usage: tools/state_check.py <game.zip|game.chd> [--frames 1500] [--at 700] [--seed 1] [--interpreter]
"""
import argparse, os, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LAUNCHER = os.path.join(os.environ.get('NGL_BIN_DIR', os.path.join(ROOT, 'build/cmake')), 'neogeo-launcher')


def run(game, frames, env_extra, wav, hashlog, extra):
    env = dict(os.environ, NGL_HASHLOG=hashlog, **env_extra)
    cmd = [LAUNCHER, game, '--headless', str(frames), '--wav', wav, '--no-card'] + extra
    r = subprocess.run(cmd, env=env, capture_output=True, text=True)
    if r.returncode:
        sys.exit(f'launcher failed ({r.returncode}):\n{r.stderr[-2000:]}')
    return r.stderr


def wav_data(path):
    d = open(path, 'rb').read()
    return d[44:]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('game')
    ap.add_argument('--frames', type=int, default=1500)
    ap.add_argument('--at', type=int, default=700)
    ap.add_argument('--seed', default='1')
    ap.add_argument('--interpreter', action='store_true')
    a = ap.parse_args()
    extra = ['--interpreter'] if a.interpreter else []
    with tempfile.TemporaryDirectory() as t:
        st = os.path.join(t, 'check.state')
        log_a = run(a.game, a.frames, {'NGL_RANDOM_INPUT': a.seed, 'NGL_STATE_SAVE': f'{st}@{a.at}'},
                    os.path.join(t, 'a.wav'), os.path.join(t, 'a.hash'), extra)
        if not os.path.exists(st):
            sys.exit('no state written:\n' + log_a[-2000:])
        run(a.game, a.frames - a.at, {'NGL_RANDOM_INPUT': a.seed, 'NGL_STATE_LOAD': st},
            os.path.join(t, 'b.wav'), os.path.join(t, 'b.hash'), extra)
        ha = {l.split()[0]: l for l in open(os.path.join(t, 'a.hash'))}
        hb = [l for l in open(os.path.join(t, 'b.hash'))]
        bad = [l for l in hb if ha.get(l.split()[0]) != l]
        wa, wb = wav_data(os.path.join(t, 'a.wav')), wav_data(os.path.join(t, 'b.wav'))
        sound_ok = len(wb) > 0 and wa.endswith(wb)
        native = 'interpreter' if a.interpreter else ('native' if 'recomp:' in log_a else 'interpreter (no game library)')
        print(f'{os.path.basename(a.game)}: state {os.path.getsize(st) // 1024} KiB, {len(hb)} frames after the load '
              f'({native}): picture/RAM {"bit-exact" if not bad and hb else f"{len(bad)} frames differ"}, '
              f'sound {"bit-exact" if sound_ok else "differs"}')
        if bad:
            print('first difference:', bad[0].strip(), '/', ha.get(bad[0].split()[0], 'missing').strip())
        return 0 if hb and not bad and sound_ok else 1


if __name__ == '__main__':
    sys.exit(main())
