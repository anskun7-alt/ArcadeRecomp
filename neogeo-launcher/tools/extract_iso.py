#!/usr/bin/env python3
"""Extracts the ISO9660 file system from track 1 (MODE1/2352) of a BIN image.

Usage: extract_iso.py <disc.bin> <target-dir>
Reads only the sectors of the data track (2352-byte raw sectors, 2048 bytes of user data from offset 16).
"""
import os, struct, sys

RAW, USER, HDR = 2352, 2048, 16

class Disc:
    def __init__(self, path):
        self.f = open(path, 'rb')
    def sector(self, lba):
        self.f.seek(lba * RAW + HDR)
        return self.f.read(USER)
    def read(self, lba, size):
        out = bytearray()
        while len(out) < size:
            out += self.sector(lba); lba += 1
        return bytes(out[:size])

def walk(d, lba, size, path, out, listing):
    data = d.read(lba, size)
    pos = 0
    while pos < len(data):
        ln = data[pos]
        if ln == 0:  # rest of the sector empty
            pos = (pos // USER + 1) * USER
            continue
        rec = data[pos:pos + ln]
        elba = struct.unpack_from('<I', rec, 2)[0]
        esize = struct.unpack_from('<I', rec, 10)[0]
        flags = rec[25]
        nlen = rec[32]
        name = rec[33:33 + nlen]
        pos += ln
        if name in (b'\x00', b'\x01'):
            continue
        name = name.decode('ascii').split(';')[0]
        full = os.path.join(path, name)
        if flags & 2:
            os.makedirs(os.path.join(out, full), exist_ok=True)
            walk(d, elba, esize, full, out, listing)
        else:
            with open(os.path.join(out, full), 'wb') as fo:
                fo.write(d.read(elba, esize))
            listing.append((full, elba, esize))

def main():
    src, out = sys.argv[1], sys.argv[2]
    d = Disc(src)
    pvd = d.sector(16)
    assert pvd[1:6] == b'CD001', 'no ISO9660 PVD found'
    root = pvd[156:156 + 34]
    rlba = struct.unpack_from('<I', root, 2)[0]
    rsize = struct.unpack_from('<I', root, 10)[0]
    os.makedirs(out, exist_ok=True)
    listing = []
    walk(d, rlba, rsize, '', out, listing)
    for name, lba, size in sorted(listing):
        print(f'{name:16s} lba={lba:6d} size={size:8d}')

if __name__ == '__main__':
    main()
