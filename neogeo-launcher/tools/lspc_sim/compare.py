#!/usr/bin/env python3
"""Compare the launcher with the LSPC simulation: compare.py <prefix>

<prefix>.spr/.wr/.pix come from the launcher (NGL_LSPCLOG=<prefix>:F[:N]), <prefix>.sim from replay.
Two frames are recorded; sprites and pixels are compared in the second (NEO-CMC needs the first as history).
- sprites: per display line the C-ROM fetches (tile, tile row) in list order
- pixels: the palette index of every visible pixel (output delay found once, 15 pixels)
- interrupts: timer interrupts (line, pixel) in the second frame; only meaningful if the game reloads the timer
  within the recording.
Not covered by the simulation: the palette RAM itself."""
import struct, sys
pre = sys.argv[1]
def vpos(r): return r - 0x100 if r >= 0x100 else r + 8
def order(px): return px - 0x100 if px >= 0x100 else px - 0x80 + 256

sim_c, sim_x, irq_s = {}, {}, set()
for l in open(pre + '.sim'):
    p = l.split()
    if p[0] == 'C':
        r, pb = int(p[1], 16), int(p[3], 16)
        sim_c.setdefault((vpos(r) + 1) % 264, []).append((order(int(p[2], 16)), (pb & 0xFFFF) | ((pb >> 20) & 0xF) << 16, (pb >> 16) & 0xF))
    elif p[0] == 'X':
        sim_x.setdefault(vpos(int(p[1], 16)), {})[order(int(p[2], 16))] = int(p[3], 16)
    elif p[0] == 'IRQ':
        irq_s.add((int(p[2]), int(p[3])))

ours = {}
for l in open(pre + '.spr'):
    v, k, n, t, row, x = l.split()
    ours.setdefault(int(v), []).append((int(t, 16), int(row)))
bad = []
for d in range(16, 240):
    b = ours.get(d, [])
    # entries 94/95 of a full line are fetched at the start of the next line (order 2, 6)
    a = [(t, r) for o, t, r in sorted(sim_c.get(d, [])) if o >= 10] + \
        [(t, r) for o, t, r in sorted(sim_c.get((d + 1) % 264, [])) if o < 10]
    a = a[:len(b)]
    if a != b: bad.append(d)
print('sprite lines differing:', len(bad), bad[:20])

raw = open(pre + '.pix', 'rb').read()
pix = {struct.unpack_from('<h', raw, i)[0]: struct.unpack_from('<320H', raw, i + 2) for i in range(0, len(raw), 642)}
DX = 15
badp = []
for y in sorted(pix):
    s = sim_x.get(y, {})
    d = [x for x in range(320) if s.get(x + DX, -1) != pix[y][x]]
    if d: badp.append((y, len(d), d[0], pix[y][d[0]], s.get(d[0] + DX, -1)))
print('pixel lines differing:', len(badp), 'of', len(pix))
for b in badp[:8]: print('  line %d: %d pixels, first x %d launcher %03x simulation %03x' % b)

irq_o = {tuple(map(int, l.split()[2:4])) for l in open(pre + '.wr') if l.startswith('# irq')}
o2 = {x for x in irq_o if 264 <= x[0] < 528}; s2 = {x for x in irq_s if 264 <= x[0] < 528}
print('timer interrupts in frame 2: launcher', len(o2), 'simulation', len(s2),
      'only launcher', sorted(o2 - s2)[:4], 'only simulation', sorted(s2 - o2)[:4])
