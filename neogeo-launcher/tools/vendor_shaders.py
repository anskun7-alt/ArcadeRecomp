#!/usr/bin/env python3
"""Copy the bundled shader presets and exactly the shader files they need into third_party/shaders/.

Bundled presets:
  sonkun/...                        Sonkun's crt-guest-advanced-hd presets (used with permission)
  crt/crt-guest-advanced*.slangp    guest(r)'s own presets from libretro/slang-shaders
  presets/crt-royale*.slangp,       the crt-royale presets of libretro/slang-shaders' presets folder
  presets/crt-royale-fast/**        (crt-royale-fast incl. its 4k variants)
  crt/crt-royale-fake-bloom.slangp  single presets asked for by players; fake-bloom is written to presets/ (next to
  crt/crt-aperture.slangp           the other crt-royale presets) with its relative paths adjusted

The presets reference .slang passes, #include files, LUT textures and other presets through relative paths
that assume the libretro/slang-shaders layout (sonkun/ sits next to crt/). This script follows every reference
(shaderN, texture entries, #reference, #include) and copies the closure with the same relative layout, so the
bundled tree works on its own, without RetroArch.

usage: tools/vendor_shaders.py --slang-shaders <libretro/slang-shaders checkout> --sonkun <dir containing sonkun/>
                               [--out third_party/shaders]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys

GUEST_PRESETS = ['crt/crt-guest-advanced.slangp', 'crt/crt-guest-advanced-fast.slangp',
                 'crt/crt-guest-advanced-fastest.slangp', 'crt/crt-guest-advanced-hd.slangp',
                 'crt/crt-guest-advanced-ntsc.slangp', 'crt/crt-guest-advanced-pal.slangp']

EXTRA_PRESETS = ['crt/crt-royale-fake-bloom.slangp', 'crt/crt-aperture.slangp']
RELOCATE = {'crt/crt-royale-fake-bloom.slangp': 'presets/crt-royale-fake-bloom.slangp'}

import glob


def royale_presets(src):
    """the crt-royale presets of the presets folder, relative to src"""
    out = []
    for pat in ('presets/crt-royale*.slangp', 'presets/crt-royale-fast/**/*.slangp'):   # not imgborder-royale-*
        out += [os.path.relpath(p, src) for p in glob.glob(os.path.join(src, pat), recursive=True)]
    return sorted(out)


FILE_EXT = ('.slang', '.slangp', '.png', '.jpg', '.jpeg', '.bmp', '.tga', '.inc', '.h', '.glsl')


def preset_refs(text):
    """relative paths a preset refers to"""
    refs = []
    for line in text.splitlines():
        s = line.strip()
        m = re.match(r'#reference\s+"([^"]+)"', s)
        if m:
            refs.append(m.group(1))
            continue
        m = re.match(r'([A-Za-z0-9_]+)\s*=\s*"?([^"]*)"?\s*$', s)
        if m and m.group(2).lower().endswith(FILE_EXT):
            refs.append(m.group(2))
    return refs


def slang_refs(text):
    return re.findall(r'^\s*#include\s+"([^"]+)"', text, re.M)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--slang-shaders', required=True)
    ap.add_argument('--sonkun', required=True, help='directory that contains the sonkun/ folder')
    ap.add_argument('--out', default=os.path.join(os.path.dirname(__file__), '..', 'third_party', 'shaders'))
    a = ap.parse_args()
    src = os.path.realpath(a.slang_shaders)
    out = os.path.realpath(a.out)

    # virtual tree: relative path -> source file
    tree = {}
    for root, _, files in os.walk(os.path.join(a.sonkun, 'sonkun')):
        for f in files:
            if f.endswith('.slangp'):
                full = os.path.join(root, f)
                tree[os.path.relpath(full, a.sonkun)] = full
    for p in GUEST_PRESETS + EXTRA_PRESETS + royale_presets(src):
        tree[p] = os.path.join(src, p)

    todo = list(tree)
    missing = []
    while todo:
        rel = todo.pop()
        path = tree[rel]
        if not rel.endswith(('.slang', '.slangp', '.inc', '.h', '.glsl')):
            continue
        with open(path, encoding='utf-8', errors='replace') as fp:
            text = fp.read()
        refs = preset_refs(text) if rel.endswith('.slangp') else slang_refs(text)
        for r in refs:
            dep = os.path.normpath(os.path.join(os.path.dirname(rel), r.replace('\\', '/')))
            if dep.startswith('..'):
                missing.append(f'{rel}: {r} (outside the tree)')
                continue
            if dep in tree:
                continue
            full = os.path.join(src, dep)
            if not os.path.isfile(full):
                missing.append(f'{rel}: {r}')
                continue
            tree[dep] = full
            todo.append(dep)

    if missing:
        print('unresolved references:', file=sys.stderr)
        for m in sorted(set(missing)):
            print('  ' + m, file=sys.stderr)
        return 1

    keep = ('LICENSES.md', 'COPYING.GPL-2', 'COPYING.GPL-3')   # maintained by hand
    if os.path.isdir(out):
        for e in os.listdir(out):
            if e in keep:
                continue
            q = os.path.join(out, e)
            shutil.rmtree(q) if os.path.isdir(q) else os.remove(q)
    for rel, full in sorted(tree.items()):
        dst = os.path.join(out, RELOCATE.get(rel, rel))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if rel in RELOCATE:   # rewrite the preset's references relative to its new folder
            with open(full, encoding='utf-8') as fp:
                text = fp.read()
            for r in sorted(set(preset_refs(text)), key=len, reverse=True):
                dep = os.path.normpath(os.path.join(os.path.dirname(rel), r.replace('\\', '/')))
                new = os.path.relpath(dep, os.path.dirname(RELOCATE[rel])).replace(os.sep, '/')
                text = text.replace('"' + r + '"', '"' + new + '"')
            with open(dst, 'w', encoding='utf-8') as fp:
                fp.write(text)
        else:
            shutil.copyfile(full, dst)

    commit = subprocess.run(['git', '-C', src, 'rev-parse', 'HEAD'], capture_output=True, text=True).stdout.strip()
    with open(os.path.join(out, 'SOURCE.txt'), 'w') as fp:
        fp.write(f'libretro/slang-shaders commit: {commit or "unknown"}\n')
        fp.write(f'sonkun presets: {os.path.basename(os.path.realpath(a.sonkun))}\n')
        fp.write(f'files: {len(tree)}\n')
    n_presets = sum(1 for r in tree if r.endswith('.slangp'))
    print(f'{len(tree)} files ({n_presets} presets) -> {out}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
