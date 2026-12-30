#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Takes files out of a program that holds them as resources (Windows only):

    python3 -I scripts/exe_without.py <program.exe> <NAME> ...

ScummVM brings its data files that way. A file that is not in it is told, and nothing is changed then.
"""
import ctypes
import os
import sys
from ctypes import wintypes as w

KIND, LANGUAGE = 256, 1033          # what ScummVM keeps its files as


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    path, names = os.path.abspath(sys.argv[1]), sys.argv[2:]
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.LoadLibraryExW.restype = w.HMODULE
    k.LoadLibraryExW.argtypes = [w.LPCWSTR, w.HANDLE, w.DWORD]
    k.FindResourceExW.restype = w.HANDLE
    k.FindResourceExW.argtypes = [w.HMODULE, ctypes.c_void_p, w.LPCWSTR, w.WORD]
    k.FreeLibrary.argtypes = [w.HMODULE]
    k.BeginUpdateResourceW.restype = w.HANDLE
    k.BeginUpdateResourceW.argtypes = [w.LPCWSTR, w.BOOL]
    k.UpdateResourceW.argtypes = [w.HANDLE, ctypes.c_void_p, w.LPCWSTR, w.WORD, ctypes.c_void_p, w.DWORD]
    k.EndUpdateResourceW.argtypes = [w.HANDLE, w.BOOL]
    program = k.LoadLibraryExW(path, None, 2)          # as data: nothing of it runs
    if not program:
        sys.exit(f"STOP: {path} cannot be read ({ctypes.get_last_error()})")
    missing = [n for n in names if not k.FindResourceExW(program, KIND, n, LANGUAGE)]
    k.FreeLibrary(program)
    if missing:
        sys.exit(f"STOP: not in {os.path.basename(path)}: {', '.join(missing)}")
    before = os.path.getsize(path)
    change = k.BeginUpdateResourceW(path, False)
    ok = bool(change) and all(k.UpdateResourceW(change, KIND, n, LANGUAGE, None, 0) for n in names)
    if not (change and k.EndUpdateResourceW(change, not ok) and ok):
        sys.exit(f"STOP: {path} could not be changed ({ctypes.get_last_error()})")
    print(f"{os.path.basename(path)}: {before / 1048576:.0f} -> {os.path.getsize(path) / 1048576:.0f} MB")


main()
