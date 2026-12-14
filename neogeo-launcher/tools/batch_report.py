#!/usr/bin/env python3
"""Evaluates a run of tools/batch_ngcd.sh: batch_report.py <output-dir> [--md file]"""
import sys, glob, os, re, collections

def colors(p):
    try:
        d = open(p, 'rb').read().split(b'\n', 3)[3]
        return len(set(d[i:i+3] for i in range(0, len(d), 3 * 53)))
    except Exception:
        return -1

S = sys.argv[1]
rows = []; unh = collections.Counter(); unhg = collections.defaultdict(set)
miss = collections.Counter()
for log in sorted(glob.glob(S + '/*.log')):
    n = os.path.basename(log)[:-4]
    t = open(log, errors='replace').read()
    m = re.search(r'exit=(\d+)', t); ex = m.group(1) if m else '?'
    u = re.findall(r'unhandled BIOS entry (\w+)', t)
    for x in set(u): unh[x] += 1; unhg[x].add(n)
    for m in re.findall(r'file (\S+) missing', t): miss[m] += 1
    cd = len(re.findall(r'^CDDA', t, re.M)); snd = len(re.findall(r'^snd cmd', t, re.M))
    c = [colors(f'{S}/{n}.{k}.ppm') for k in ('600', '1500', 'end')]
    status = 'image' if max(c) > 2 else 'black'
    rows.append(dict(name=n, exit=ex, colors=c, cdda=cd, snd=snd, unh=len(u), status=status))
ok = [r for r in rows if r['status'] == 'image']
print(f"runs: {len(rows)}  with image: {len(ok)}  black: {len(rows) - len(ok)}")
for r in rows:
    if r['status'] != 'image': print('  black:', r['name'], 'snd', r['snd'], 'cdda', r['cdda'], 'unh', r['unh'])
print('Unhandled BIOS entries:')
for k, v in unh.most_common(): print('  ', k, v, sorted(unhg[k])[:5])
print('missing files:', miss.most_common(10))
if '--md' in sys.argv:
    with open(sys.argv[sys.argv.index('--md') + 1], 'w') as f:
        f.write('| Game | Status | Sound commands | CD-DA commands | missing BIOS calls |\n|---|---|---|---|---|\n')
        for r in rows:
            f.write(f"| {r['name']} | {r['status']} | {r['snd']} | {r['cdda']} | {r['unh']} |\n")
