#!/usr/bin/env python3
"""Small 68000 disassembler (Capstone) for spot checks: dis68k.py <file> <start_hex> [count] [base_hex]"""
import sys, capstone
f, start = sys.argv[1], int(sys.argv[2], 16)
n = int(sys.argv[3]) if len(sys.argv) > 3 else 40
base = int(sys.argv[4], 16) if len(sys.argv) > 4 else 0
d = open(f, 'rb').read()
md = capstone.Cs(capstone.CS_ARCH_M68K, capstone.CS_MODE_BIG_ENDIAN | capstone.CS_MODE_M68K_000)
for i, ins in enumerate(md.disasm(d[start - base:], start)):
    if i >= n: break
    print(f'{ins.address:06x}: {ins.bytes.hex():20s} {ins.mnemonic} {ins.op_str}')
