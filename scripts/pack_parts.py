#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Packs the big parts of a staged package, so that it is small to download:

    python3 scripts/pack_parts.py <folder ArcadeLauncher> [--jobs N] [--known FOLDER] [--quick] [--keep] [--block KB]

engines/<id>/ becomes engines/<id>.part, and the Capcom parts runtime/ag-<game>-v1.dll become runtime/capcom.whole and a
small runtime/ag-<game>-v1.part each. The launcher opens a part when a game first needs it (neogeo-launcher/src/ag_parts.cpp:
the files are described there). What the launcher reads without opening a part stays in the folder as it is, and so do the
licences: whoever unpacks the package can read them.

--known: another folder ArcadeLauncher, packed before; what is the same there is copied instead of packed again, which takes
seconds instead of ten minutes. --quick packs worse but fast, for tests. --keep leaves the unpacked files where they are. --block: how much is packed by
itself, for tests too.
Needs Python 3.14 (compression.zstd). The same files always give the same parts.
"""
import argparse
import concurrent.futures
import hashlib
import lzma
import os
import re
import shutil
import sys
import zlib
from compression import zstd

LISTS = re.compile(r"\.tsv$", re.I)     # read by the launcher itself, for every file of the player
LICENCES = re.compile(r"(^|/)(licen[sc]es?|copying|copyright|authors|notices?|third[-_ ]?party)[^/]*(/|$)|licen[sc]e|(^|/)l?gpl[^/]*$", re.I)
BLOCK = 96 << 10                        # KB. Each is unpacked by itself: smaller blocks open faster, bigger ones pack better
P = zstd.CompressionParameter


def number(value, size):
    return int(value).to_bytes(size, "little")


def write(path, data):
    with open(path + ".new", "wb") as f:
        f.write(data)
    os.replace(path + ".new", path)


def had(known, name, out, head):
    """Is the same part there already? Its first 32 bytes name what is in it and how it was cut."""
    old = os.path.join(known, name) if known else ""
    if not os.path.isfile(old):
        return False
    with open(old, "rb") as f:
        if f.read(32) != head[:32]:
            return False
    shutil.copyfile(old, out + ".new")
    os.replace(out + ".new", out)
    return True


def smallest(data, programs, quick):
    """One block: (what comes out of LZMA, its five bytes of properties)"""
    best = None
    ways = [(3, 2)] if programs or quick else [(3, 2), (4, 0)]      # (lc, pb: tables and pictures, text)
    for lc, pb in ways:
        size = max(4096, min(len(data), 1 << 28))
        last = {"id": lzma.FILTER_LZMA1, "preset": 1 if quick else 9 | lzma.PRESET_EXTREME, "dict_size": size, "lc": lc, "lp": 0, "pb": pb}
        chain = [{"id": lzma.FILTER_X86}, last] if programs else [last]
        out = lzma.compress(data, format=lzma.FORMAT_RAW, filters=chain)
        if best is None or len(out) < len(best[0]):
            best = (out, bytes([pb * 45 + lc]) + number(size, 4))
    return best


def pack_engine(folder, out, pool, quick, block, known):
    """All files of a folder into one file. Returns the names of those that must also stay beside it"""
    names = sorted(os.path.relpath(os.path.join(d, f), folder).replace(os.sep, "/") for d, _, fs in os.walk(folder) for f in fs)
    inside = [n for n in names if not LISTS.search(n)]
    ending = lambda n: os.path.splitext(n)[1].lower()
    programs = [n for n in inside if ending(n) in (".exe", ".dll")]
    rest = sorted((n for n in inside if n not in set(programs)), key=lambda n: (ending(n), n))
    if not programs:
        sys.exit(f"STOP: no program in {folder}")
    sums = hashlib.sha256()
    def content(some):
        for n in some:
            with open(os.path.join(folder, n), "rb") as f:
                yield f.read()
    order = programs + rest
    table = b"".join(number(len(n.encode()), 2) + n.encode() + number(os.path.getsize(os.path.join(folder, n)), 8) for n in order)
    sums.update(table)
    blocks = []
    def cut(first, some, is_program):
        hold = bytearray(first)
        for data in content(some):
            sums.update(data)
            hold += data
            while len(hold) >= block:
                blocks.append((bytes(hold[:block]), is_program))
                del hold[:block]
        if hold:
            blocks.append((bytes(hold), is_program))
    cut(table, programs, True)
    cut(b"", rest, False)
    mark = sums.hexdigest()[:8]
    head = b"AGPART1\n" + mark.encode() + number(len(order), 4) + number(len(blocks), 4) + number(sum(len(b) for b, _ in blocks), 8)
    stay = [n for n in names if LISTS.search(n) or LICENCES.search(n)]
    if had(known, "engines/" + os.path.basename(out), out, head):
        return stay
    packed = list(pool.map(lambda b: smallest(b[0], b[1], quick), blocks))
    for (data, is_program), (small, props) in zip(blocks, packed):
        head += number(len(small), 8) + number(len(data), 8) + bytes([is_program]) + props + number(zlib.crc32(data), 4)
    write(out, head + b"".join(small for small, _ in packed))
    return stay


def pack_capcom(runtime, pool, quick, known):
    names = sorted(f for f in os.listdir(runtime) if re.fullmatch(r"ag-[a-z0-9_]+-v\d+\.dll", f))
    if not names:
        return []
    data = {}
    for n in names:
        with open(os.path.join(runtime, n), "rb") as f:
            data[n] = f.read()
    log = max(20, (2 * max(map(len, data.values()))).bit_length())
    def small(d, like, level):
        options = {P.compression_level: level, P.window_log: log, P.checksum_flag: 1, P.content_size_flag: 1}
        if level < 10:
            options[P.enable_long_distance_matching] = 1    # (else the fast levels do not find all that two games have in common)
        return zstd.compress(d, options=options, zstd_dict=zstd.ZstdDict(like, is_raw=True).as_prefix if like else None)
    # the whole one: the one that the others differ least from, tried with a few of them
    some = names[:: max(1, len(names) // 8)]
    if len(names) > 1:
        cost = dict(zip(names, pool.map(lambda w: len(small(data[w], None, 3)) + sum(len(small(data[n], data[w], 3)) for n in some if n != w) * len(names) // len(some), names)))
        whole = min(names, key=lambda n: (cost[n], n))
    else:
        whole = names[0]
    level = 3 if quick else 22
    mark = lambda d: hashlib.sha256(d).hexdigest()[:8].encode()
    first = mark(data[whole])
    def one(n, like, name):
        d, out = data[n], os.path.join(runtime, name)
        head = b"AGDIFF1\n" + mark(d) + first + number(len(d), 8)
        if not had(known, "runtime/" + name, out, head):
            write(out, head + small(d, like, level))
    one(whole, None, "capcom.whole")
    list(pool.map(lambda n: one(n, data[whole], n[:-4] + ".part"), names))
    print(f"Capcom: {len(names)} parts, the whole one is {whole[:-4]}")
    return names


def main():
    a = argparse.ArgumentParser(description="Pack the big parts of a staged package.")
    a.add_argument("package")
    a.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2))
    a.add_argument("--known")
    a.add_argument("--quick", action="store_true")
    a.add_argument("--keep", action="store_true")
    a.add_argument("--block", type=int, default=BLOCK)
    a = a.parse_args()
    engines, runtime = os.path.join(a.package, "engines"), os.path.join(a.package, "runtime")
    if not os.path.isdir(engines):
        sys.exit(f"STOP: no folder engines in {a.package}")
    mb = lambda n: f"{n / 1048576:7.1f}"
    before = after = 0
    with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
        for e in sorted(os.listdir(engines)):
            folder, out = os.path.join(engines, e), os.path.join(engines, e + ".part")
            if not os.path.isdir(folder):
                continue
            size = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(folder) for f in fs)
            stay = set(pack_engine(folder, out, pool, a.quick, a.block << 10, a.known))
            before += size
            after += os.path.getsize(out)
            print(f"{mb(size)} -> {mb(os.path.getsize(out))} MB  {e}", flush=True)
            if a.keep:
                continue
            for d, _, fs in os.walk(folder, topdown=False):
                for f in fs:
                    if os.path.relpath(os.path.join(d, f), folder).replace(os.sep, "/") not in stay:
                        os.remove(os.path.join(d, f))
                if d != folder and not os.listdir(d):
                    os.rmdir(d)
            if not os.listdir(folder):
                os.rmdir(folder)
        if os.path.isdir(runtime):
            names = pack_capcom(runtime, pool, a.quick, a.known)
            size = sum(os.path.getsize(os.path.join(runtime, n)) for n in names)
            small = sum(os.path.getsize(os.path.join(runtime, n)) for n in os.listdir(runtime) if n.endswith((".part", ".whole")))
            before += size
            after += small
            if names:
                print(f"{mb(size)} -> {mb(small)} MB  Capcom")
            if not a.keep:
                for n in names:
                    os.remove(os.path.join(runtime, n))
    print(f"{mb(before)} -> {mb(after)} MB  all")


if __name__ == "__main__":
    main()
