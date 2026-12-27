#!/usr/bin/env python3
"""The arcade games that Flycast knows, made short for the launcher (neogeo-launcher/src/ag_engines.cpp).

    python3 flycast_list.py naomi_roms.cpp arcade-sets.tsv

naomi_roms.cpp is Flycast's own list (core/hw/naomi, GPL-2.0-or-later) of the version that is in the package. First one line
for each BIOS: ":bios", the name of its ZIP, the checksums of the files of which one is enough. Then one line for each game:
set, title, the set whose files it also uses, the BIOS its board starts with, the disc that belongs to it, the checksums of
its own files and of those it shares with that other set. Files that Flycast starts without are left out."""
import re, sys

WORDS = re.compile(r'"(?:[^"\\]|\\.)*"|[{}]|[^\s,{}"]+')

def lists(text, name):
    """what stands in the braces of the array of this name: lists in lists, their words as they are"""
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r'("(?:[^"\\\n]|\\.)*")|//[^\n]*', lambda m: m[1] or " ", text)
    at = text.index("{", re.search(rf"\b{name}\s*\[\]\s*=", text).end())
    open_ones, top = [], None
    for m in WORDS.finditer(text, at):
        word = m[0]
        if word == "{": open_ones.append([])
        elif word == "}":
            done = open_ones.pop()
            if not open_ones: top = done; break
            open_ones[-1].append(done)
        else: open_ones[-1].append(word)
    return top

def plain(word): return "" if word in ("nullptr", "NULL") else word.strip('"').replace('\\"', '"')

def main(source, to):
    text = open(source, encoding="utf-8").read()
    zips, bios_files = {}, {}   # a BIOS that is in another one's ZIP has that name behind its files
    for b in lists(text, "BIOS"):
        if len(b) < 2 or not isinstance(b[1], list): continue
        zips[plain(b[0])] = plain(b[2]) if len(b) > 2 else plain(b[0])
        for f in b[1]:   # region, name, offset, length, crc, kind
            if len(f) < 6 or f[5] == "Normal": bios_files.setdefault(zips[plain(b[0])], {})[int(f[4], 16)] = True
    games = {}
    for g in lists(text, "Games"):
        # name, parent_name, description, size, key, bios, cart_type, rotation, {files}, then gdrom_name
        if len(g) < 9 or not isinstance(g[8], list): continue
        name, parent, title, bios, files = plain(g[0]), plain(g[1]), plain(g[2]), plain(g[5]) or "naomi", g[8]
        crcs = []
        for f in files:   # name, offset, length, crc, kind
            if len(f) > 4 and f[4] in ("Copy", "Eeprom"): continue
            crc = int(f[3], 16) if len(f) > 3 and f[3].startswith("0x") else 0
            if crc and crc not in crcs: crcs.append(crc)
        games[name] = (title, parent, zips[bios], plain(g[9]) if len(g) > 9 and isinstance(g[9], str) else "", crcs)
    if len(games) < 200: sys.exit("That is not Flycast's list of games.")
    with open(to, "w", encoding="utf-8", newline="\n") as f:
        for name, crcs in sorted(bios_files.items()):
            if any(g[2] == name for g in games.values()): f.write(f":bios\t{name}\t" + ",".join(f"{c:08x}" for c in crcs) + "\n")
        for name, (title, parent, bios, disc, crcs) in sorted(games.items()):
            shared = set(games[parent][4]) if parent in games else set()
            own = [c for c in crcs if c not in shared]
            if not own: own, shared = crcs, set()   # the same files in another cabinet
            f.write("\t".join((name, title, parent, bios, disc, ",".join(f"{c:08x}" for c in own), ",".join(f"{c:08x}" for c in crcs if c not in own))) + "\n")
    print(len(games), "arcade games")

if __name__ == "__main__": main(*sys.argv[1:3])
