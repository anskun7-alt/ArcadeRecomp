#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# service_line.py <online_service.txt with the address> <where the package's goes>: the address of the online service, mixed
# up as the launcher reads it (ag_paths.h, service_line). It is never printed. Neither file belongs into Git.
import re
import sys

text = open(sys.argv[1], encoding="utf-8-sig").read()
found = re.search(r"^\s*(https?://\S+?)/?\s*$", text, re.M)
if not found:
    sys.exit("no address in " + sys.argv[1])
out, before = "ag:", 0x5A
for n, c in enumerate(found.group(1).encode("ascii")):
    before = c ^ before ^ (((3 + 2 * n) * 29 + 7) & 0xFF)
    out += "%02x" % before
open(sys.argv[2], "w", encoding="ascii", newline="\r\n").write(out + "\n")
print("written: %d signs" % len(found.group(1)))
