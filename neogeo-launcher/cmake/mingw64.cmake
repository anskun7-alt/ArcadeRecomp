# Cross build for Windows (x86-64) with MinGW-w64 on Linux:
#   cmake -S . -B build/win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw64.cmake -DNGL_HOST_M68KMAKE=build/cmake/m68kmake
# Needs x86_64-w64-mingw32-gcc/g++ and SDL2 for MinGW (Fedora: mingw64-gcc-c++ mingw64-SDL2).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER x86_64-w64-mingw32-gcc)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++)
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)
# NGL_MINGW_ROOT: where SDL2 for MinGW lives (Fedora: the MinGW sysroot; elsewhere e.g. the official
# SDL2-devel-*-mingw/x86_64-w64-mingw32 folder). The compiler's own libraries (opengl32, winmm) are found in
# Fedora's or Debian/Ubuntu's MinGW folders.
if(NOT NGL_MINGW_ROOT)
  set(NGL_MINGW_ROOT /usr/x86_64-w64-mingw32/sys-root/mingw)
endif()
set(CMAKE_FIND_ROOT_PATH ${NGL_MINGW_ROOT} /usr/x86_64-w64-mingw32/sys-root/mingw /usr/x86_64-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(PKG_CONFIG_EXECUTABLE x86_64-w64-mingw32-pkg-config CACHE FILEPATH "")
