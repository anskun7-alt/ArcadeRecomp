LICENCES OF WHAT IS IN THIS FOLDER

(This text belongs to the older packages that scripts/neo_make_share.sh makes, up to 0.6. Newer packages have
scripts/PILOT-NOTICES.txt in their folder "licenses" instead.)

The program neogeo-launcher.exe of this build, as a whole: GNU General Public License version 3 (GPL-3.0.txt).
It is made of:

  Neo Geo Launcher 0.19 (commit 34b670f), by vornoff          MIT        neogeo-launcher-LICENSE-MIT.txt
      https://github.com/vornoff/neogeo-launcher
  Online play code (port/netplay.cpp and its headers, unchanged) of cps2recomp (commit 9b61346), by tmcleroy
      https://github.com/tmcleroy/cps2recomp                   GPL-3.0    GPL-3.0.txt
  The changes that join the two (ArcadeRecomp)                 GPL-3.0 for the online part (src/ngl_net.*, src/net),
                                                               MIT for the changes to the launcher's own files
  neogeorecomp, Musashi, chips, ymfm, libchdr (with miniz, zstd, dr_flac), Dear ImGui, dr_mp3
                                                               see the files of those names here
  SDL2 (SDL2.dll)                                              zlib       SDL2-LICENSE.txt
  GCC runtime libraries, linked in                             GPL-3.0 with the GCC Runtime Library Exception

Complete source of this build: the folder "source" beside this one
  - neogeo-launcher-with-online-play-source.zip : the whole changed program, ready to build (MSYS2 UCRT64: cmake, ninja, gcc, SDL2)
  - changes-to-neogeo-launcher-34b670f.patch    : the same changes as a patch on the original commit

Tools beside the program, used to prepare a game on your PC (separate programs, not part of neogeo-launcher.exe):

  m68krecomp.exe, tools\*.py, src\, third_party\     from the Neo Geo Launcher (MIT) and neogeorecomp
  tcc\  TinyCC 0.9.28rc, commit 79ba9908               LGPL-2.1   tinycc-COPYING-LGPL-2.1.txt
        built unchanged from https://repo.or.cz/tinycc.git
  python\  Python 3.14.7 as built by the MSYS2 project  PSF-2.0    python-LICENSE.txt
        (package mingw-w64-ucrt-x86_64-python 3.14.7-1, https://packages.msys2.org; tests, Tk, pip and unused parts left out)
        with its libraries: libffi, zlib, bzip2, xz (liblzma), zstd, expat, mpdecimal, libwinpthread, GCC runtime
  shaders\  from the libretro slang-shaders collection   each shader's own licence is in its files
  fonts\    Press Start 2P                                SIL Open Font License   ..\fonts\OFL.txt

No game, no BIOS and no code made from a game is included.
