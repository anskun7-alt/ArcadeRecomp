#!/usr/bin/env python3
"""Renders NGCD SPR (16x16, 4bpp) or FIX tiles (8x8, 4bpp) as a greyscale PNG.
Usage: viewtiles.py spr|fix <file> <out.png> [start_tile] [count] [per_row]"""
import sys, zlib, struct
kind, src, out = sys.argv[1:4]
start = int(sys.argv[4], 0) if len(sys.argv) > 4 else 0
count = int(sys.argv[5], 0) if len(sys.argv) > 5 else 256
per = int(sys.argv[6]) if len(sys.argv) > 6 else 16
d = open(src, 'rb').read()

def spr_tile(t):
    b = d[t*128:(t+1)*128]
    px = [[0]*16 for _ in range(16)]
    # blocks: top right, bottom right, top left, bottom left (8x8 each, 32 bytes)
    for blk, (bx, by) in enumerate(((8,0),(8,8),(0,0),(0,8))):
        for y in range(8):
            o = blk*32 + y*4
            p1, p0, p3, p2 = b[o], b[o+1], b[o+2], b[o+3]
            for x in range(8):
                v = ((p0>>x)&1) | (((p1>>x)&1)<<1) | (((p2>>x)&1)<<2) | (((p3>>x)&1)<<3)
                px[by+y][bx+x] = v
    return px

def fix_tile(t):
    b = d[t*32:(t+1)*32]
    px = [[0]*8 for _ in range(8)]
    for ci, off in enumerate((0x10, 0x18, 0x00, 0x08)):
        for y in range(8):
            v = b[off+y]
            px[y][ci*2] = v & 15
            px[y][ci*2+1] = v >> 4
    return px

ts = 16 if kind == 'spr' else 8
fn = spr_tile if kind == 'spr' else fix_tile
rows = (count + per - 1)//per
W, H = per*ts, rows*ts
img = [bytearray(W) for _ in range(H)]
for i in range(count):
    t = fn(start+i)
    ox, oy = (i % per)*ts, (i//per)*ts
    for y in range(ts):
        for x in range(ts):
            img[oy+y][ox+x] = t[y][x]*17
raw = b''.join(b'\x00'+bytes(r) for r in img)
def chunk(tag, data): return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag+data))
png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 0, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')
open(out, 'wb').write(png)
