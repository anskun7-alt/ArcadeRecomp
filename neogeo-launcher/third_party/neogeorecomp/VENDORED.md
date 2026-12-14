Source: https://github.com/sp00nznet/neogeorecomp @ af96b2b4b39b42b392b17bcaa6a74a5f27088202 (MIT). Taken over: the translator tools/m68krecomp, headers, romload/musashi_glue/cpu.

Changes in the Neo Geo Launcher (all marked `NGL:` in the code):
- tools/m68krecomp/recomp.c: raw mode accepts `--entries FILE` (entry list, one hex address per line).
- The runtime bus.h is replaced by the launcher's src/rt/neogeorecomp/bus.h.
- emit.c/cpu.h: data-dependent MULU/MULS timing (like Musashi in 68000 mode).
- recomp.c: option `--exact` – budget check after every instruction, every instruction address is a re-entry point (cycle-exact time slices like Musashi).
- recomp.c (`--exact`): after writes to the SR, return to the dispatcher (immediate interrupt acceptance like Musashi).
- emit.c (`--exact`): budget check on taken forward branches too.
- Discovery rules for jump tables, inline parameters, offset tables, threaded code, pointers from other modules, zero runs, weak entries and the partition of instructions into owner routines; RAM modules (`--ram`), upper PC byte (`ng_pc_hi`). See docs/recomp.md.
