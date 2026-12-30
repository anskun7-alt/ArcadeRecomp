"""Emit the ZIP-only titles with the names, lengths and checksums of their files, never game data.

  pilot_catalog.py <cps2recomp.dat> <pilot_titles.txt> <output>   the launcher's table (both CMake builds, test_cps_pilot.sh)

A title is a game folder of cps2recomp. It plays its own ROM set and the other releases its game.cfg names. The dat has
the files of each; game.cfg says which of them is the first program file, by which a ZIP is told from every other game's.
"""
import re
import sys
from pathlib import Path
from xml.etree import ElementTree

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "cps2recomp" / "tools"))
import gamecfg

LIMIT = 32 << 20   # the largest file of a set (ag_cps_zip.h reads each into memory)


def titles(path):
    rows = [[f.strip() for f in line.split("|")] for line in Path(path).read_text(encoding="ascii").splitlines()
            if line.strip() and not line.startswith("#")]
    for row in rows:
        if len(row) != 6 or not re.fullmatch(r"[a-z0-9_]+", row[0]) or not re.fullmatch(r"[A-Za-z0-9,. -]+", row[1]):
            raise ValueError(f"Invalid title: {row}")
        if not re.fullmatch(r"[1-9][0-9]*", row[2]) or not re.fullmatch(r"[1-9][0-9]*", row[3]) or row[4] not in ("offline", "either") or row[5] not in ("yes", "no"):
            raise ValueError(f"Invalid title: {row}")
    if not rows or len({r[0] for r in rows}) != len(rows):
        raise ValueError("No titles, or one named twice")
    return rows


def revision_of(game):
    """What the catalog says after the game's name: "(USA 930422)", or " - Corner Store Legends Edition" """
    text = game.findtext("description", "")
    return text[text.rfind("(") + 1:-1] if text.endswith(")") else text[text.rfind(" - ") + 3:]


def sets_of(game):
    """The ROM sets the game's module plays, its own first: (set, checksum of its first program file)"""
    cfg = gamecfg.load(game)
    listed = [(cfg["rom_set"], cfg["program"])]
    for line in cfg.get("other_set", "").split(" || "):
        parts = [p.strip() for p in line.split("|")]
        if len(parts) >= 4 and parts[0]:
            listed.append((parts[0], parts[2]))
    listed += [(patch["rom_set"], patch["program"]) for patch, _ in gamecfg.patched(game)]
    return [(name, int(re.search(r":([0-9a-fA-F]{1,8})", program).group(1), 16)) for name, program in listed]


def generate(catalog, listed, output):
    root = {g.get("name"): g for g in ElementTree.parse(catalog).getroot().findall("game")}
    parts, sets, table, seen = "", "", "", {}
    for name, revision, count, version, play, online in titles(listed):
        cfg = gamecfg.load(name)
        rows, second = "", cfg.get("extra_set", "")   # (a game that reads another game's files too)
        buttons, players = cfg.get("buttons", ""), int(cfg.get("players", "2"))   # (for the launcher's Controls page)
        if not re.fullmatch(r"[A-Za-z0-9 |-]*", buttons) or not 1 <= players <= 4:
            raise ValueError(f"{name}: buttons or players")
        for n, (rom_set, first) in enumerate(sets_of(name)):
            game = root.get(rom_set)
            if game is None:
                raise ValueError(f"{rom_set} of {name} is not in the catalog")
            text = revision_of(game)
            entries = [(r.attrib["name"], int(r.attrib["size"]), int(r.attrib["crc"], 16)) for r in game.findall("rom")]
            if not n and (text != revision or len(entries) != int(count)):
                raise ValueError(f"{name}: the catalog has {text}, {len(entries)} files; review pilot_titles.txt")
            if any(not 0 < size <= LIMIT or not 0 <= crc <= 0xffffffff or not re.fullmatch(r"[A-Za-z0-9_.+ -]+", part) for part, size, crc in entries):
                raise ValueError(f"Invalid {rom_set} entry")
            if second:
                entries += [(r.attrib["name"], int(r.attrib["size"]), int(r.attrib["crc"], 16)) for r in root[second].findall("rom")]
            # (the first program file is of this title alone: a ZIP is never taken for two games by it. A title with a
            # second set shares it with the game it is made from, and is only offered when everything is there)
            elif seen.setdefault(first, name) != name:
                raise ValueError(f"{name} and {seen[first]} have the same first program file")
            entries.sort(key=lambda e: e[2] != first)
            if entries[0][2] != first:
                raise ValueError(f"The first program file of {rom_set} is not in the catalog")
            lines, had = "", set()
            for part, size, crc in entries:
                if (size, crc) not in had:   # (a file the board has twice is asked for once)
                    lines += f'    {{{size}u, 0x{crc:08x}u, "{part}"}},\n'
                had.add((size, crc))
            parts += f"inline constexpr Part ag_{name}_{n}_parts[] = {{\n{lines}}};\n"
            rows += f'    {{"{rom_set}", "{text}", "{game.get("cloneof") or ""}", ag_{name}_{n}_parts, {len(had)}}},\n'
        sets += f"inline constexpr Set ag_{name}_sets[] = {{\n{rows}}};\n"
        table += f'    {{"{name}", "{revision}", {version}, ag_{name}_sets, {n + 1}, {str(play == "either").lower()}, {str(bool(second)).lower()}, {str(online == "yes").lower()}, "{buttons}", {players}}},\n'
    Path(output).write_text(f"{parts}{sets}inline constexpr Title titles[] = {{\n{table}}};\n", encoding="ascii")


if __name__ == "__main__":
    generate(*sys.argv[1:])
