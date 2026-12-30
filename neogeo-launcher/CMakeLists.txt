cmake_minimum_required(VERSION 3.16)
# release version: VERSION in the source root (raised for every release, see CHANGELOG.md)
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/VERSION NGL_VERSION LIMIT_COUNT 1)
project(neogeo_launcher VERSION ${NGL_VERSION} LANGUAGES C CXX)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/VERSION)
# no build-machine paths in the binaries (__FILE__ in asserts, debug info)
add_compile_options(-ffile-prefix-map=${CMAKE_SOURCE_DIR}=. -ffile-prefix-map=${CMAKE_BINARY_DIR}=.)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
# A file's size and place as 64 bits, everywhere. On Windows "stat" has 32 otherwise, and fails for a file of 2 GB or
# more: a game on a DVD (most of the PlayStation 2 and the Wii) was never listed.
add_compile_definitions(_FILE_OFFSET_BITS=64)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)
option(NGL_REFERENCE_CPUS "Developer build with CPU interpreters for differential testing" OFF)
option(NGL_STATIC_CALLBACKS "Developer pilot for object-relative callbacks (library generation 6)" OFF)
if(NGL_STATIC_CALLBACKS)
  if(NGL_REFERENCE_CPUS)
    message(FATAL_ERROR "Static callbacks require an AOT build")
  endif()
  add_compile_definitions(NGL_STATIC_CALLBACKS)
endif()
set(NGL_Z80_GAME_SOURCE "" CACHE FILEPATH "Local tests only: static Z80 table of one cartridge (tools/recomp_z80.py)")

# --- Musashi: m68kops.c/h are generated from m68k_in.c -------------------
set(MUSASHI ${CMAKE_SOURCE_DIR}/third_party/musashi)
# m68kmake runs during the build; when cross-compiling (Windows) a host build of it is passed in
if(CMAKE_CROSSCOMPILING)
  if(NOT NGL_HOST_M68KMAKE)
    message(FATAL_ERROR "cross build: pass -DNGL_HOST_M68KMAKE=<m68kmake built for the build machine>")
  endif()
  get_filename_component(M68KMAKE ${NGL_HOST_M68KMAKE} ABSOLUTE)
  set(M68KMAKE_DEP ${M68KMAKE})
else()
  add_executable(m68kmake ${MUSASHI}/m68kmake.c)
  set(M68KMAKE m68kmake)
  set(M68KMAKE_DEP m68kmake)
endif()
add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/musashi/m68kops.c ${CMAKE_BINARY_DIR}/musashi/m68kops.h
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/musashi
  COMMAND ${M68KMAKE} ${CMAKE_BINARY_DIR}/musashi ${MUSASHI}/m68k_in.c
  DEPENDS ${M68KMAKE_DEP} ${MUSASHI}/m68k_in.c)
if(NGL_REFERENCE_CPUS)
  add_library(musashi STATIC
    ${MUSASHI}/m68kcpu.c ${MUSASHI}/m68kdasm.c ${MUSASHI}/softfloat/softfloat.c
    ${CMAKE_BINARY_DIR}/musashi/m68kops.c ${CMAKE_SOURCE_DIR}/src/musashi_glue_ngl.c)
  target_include_directories(musashi PUBLIC ${MUSASHI} ${CMAKE_BINARY_DIR}/musashi ${CMAKE_SOURCE_DIR}/src)
  target_compile_definitions(musashi PUBLIC MUSASHI_CNF="m68kconf_ngl.h")
  target_compile_options(musashi PRIVATE -w)
endif()

# --- ymfm (YM2610) --------------------------------------------------------
set(YMFM ${CMAKE_SOURCE_DIR}/third_party/ymfm/src)
add_library(ymfm STATIC ${YMFM}/ymfm_opn.cpp ${YMFM}/ymfm_adpcm.cpp ${YMFM}/ymfm_ssg.cpp)
target_include_directories(ymfm PUBLIC ${YMFM})
target_compile_options(ymfm PRIVATE -w)

# --- libchdr (read CHD images directly) ------------------------------------
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(CHDR_WANT_TESTS OFF CACHE BOOL "" FORCE)
set(CHDR_WANT_RAW_DATA_SECTOR ON CACHE BOOL "" FORCE)
# ZIP reader for cartridge sets (MAME/FBNeo) from the same miniz
set(MINIZ_ARCHIVE_APIS ON CACHE BOOL "" FORCE)
set(MINIZ_STDIO ON CACHE BOOL "" FORCE)
# compression for save states
set(MINIZ_DEFLATE_APIS ON CACHE BOOL "" FORCE)
add_subdirectory(third_party/libchdr EXCLUDE_FROM_ALL)

# --- Dear ImGui (MIT): library frontend --------------------------------------
set(IMGUI ${CMAKE_SOURCE_DIR}/third_party/imgui)
add_library(imgui STATIC ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp
  ${IMGUI}/imgui_widgets.cpp ${IMGUI}/backends/imgui_impl_sdl2.cpp ${IMGUI}/backends/imgui_impl_sdlrenderer2.cpp
  ${IMGUI}/backends/imgui_impl_opengl3.cpp)
target_include_directories(imgui PUBLIC ${IMGUI} ${IMGUI}/backends ${SDL2_INCLUDE_DIRS})
target_compile_options(imgui PRIVATE -w)

# --- Port ------------------------------------------------------------------
add_executable(neogeo-launcher
  src/main.c src/bus68k.c src/hle_bios.c src/video.c src/wide_side.c src/side_helper.c src/button_art.c src/disc.c src/cart.c src/cart_prot.c src/sound.cpp
  src/recomp_rt.c src/savestate.c src/gui.cpp src/online_code.cpp src/datfile.cpp src/settings.cpp src/neoui.cpp src/arcade_look.cpp src/lobby_ui.cpp src/controls_ui.cpp src/devices.cpp src/present.cpp src/fullscreen.cpp
  src/ag_engines.cpp src/ag_machines.cpp src/ag_core.cpp src/ag_3d.cpp src/ag_options.cpp src/ag_n64.cpp src/ag_n64_sides.cpp src/ag_edges.cpp src/ag_parts.cpp src/ag_online.cpp src/ag_pads.cpp src/ag_buttons.cpp src/ag_program_buttons.cpp src/ag_play.cpp src/ag_psp.cpp src/ag_adhoc.cpp
  src/ag_bios.cpp src/ag_guide.cpp src/ag_discs.cpp src/ag_adventures.cpp src/ag_sfx.cpp
  src/platform.c third_party/neogeorecomp/src/cpu.c)
target_compile_definitions(neogeo-launcher PRIVATE NGL_VERSION="${NGL_VERSION}")
option(AG_CPS_PILOT "Enable the isolated Windows ZIP-only pilot" OFF)
if(AG_CPS_PILOT)
  if(NOT WIN32)
    message(FATAL_ERROR "The Arcade Games pilot requires Windows")
  endif()
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  set(ag_catalog "${CMAKE_CURRENT_SOURCE_DIR}/../cps2recomp/dat/cps2recomp.dat")
  set(ag_generator "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/pilot_catalog.py")
  set(ag_titles "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/pilot_titles.txt")
  set(ag_header "${CMAKE_CURRENT_BINARY_DIR}/ag_cps_titles.inc")
  add_custom_command(OUTPUT "${ag_header}"
    COMMAND "${Python3_EXECUTABLE}" -B "${ag_generator}" "${ag_catalog}" "${ag_titles}" "${ag_header}"
    DEPENDS "${ag_generator}" "${ag_catalog}" "${ag_titles}" VERBATIM)
  target_sources(neogeo-launcher PRIVATE src/ag_cps_worker.cpp "${ag_header}")
  target_include_directories(neogeo-launcher PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
  target_compile_definitions(neogeo-launcher PRIVATE AG_CPS_PILOT)
endif()
# --- ArcadeRecomp: online play. cps2recomp's netplay.cpp (GPL-3.0, src/net/README.md), unchanged, and the Neo Geo
# machine behind it (src/ngl_net.cpp). A program built with it is under GPL-3.0 as a whole.
add_library(nglnet STATIC src/net/port/netplay.cpp src/ngl_net.cpp)
set_target_properties(nglnet PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
target_include_directories(nglnet PRIVATE src src/net/shim ${CMAKE_SOURCE_DIR}/third_party/libchdr/deps/miniz-3.1.2
  $<TARGET_PROPERTY:miniz,INTERFACE_INCLUDE_DIRECTORIES>)
target_compile_definitions(nglnet PRIVATE NGL_VERSION="${NGL_VERSION}")
target_compile_options(nglnet PRIVATE -w)
if(WIN32)
  target_link_libraries(nglnet PUBLIC ws2_32 iphlpapi winhttp)
endif()
target_link_libraries(nglnet PUBLIC miniz)
target_link_libraries(neogeo-launcher PRIVATE nglnet)
# Every Z80 encoding as native code, generated from the reference core (chips z80.h).
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(NGL_Z80_GENERIC ${CMAKE_BINARY_DIR}/z80_generic.inc)
add_custom_command(OUTPUT ${NGL_Z80_GENERIC}
  COMMAND ${Python3_EXECUTABLE} -IB ${CMAKE_SOURCE_DIR}/tools/recomp_z80.py --generic ${NGL_Z80_GENERIC}
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/recomp_z80.py ${CMAKE_SOURCE_DIR}/third_party/chips/chips/z80.h
  COMMENT "Generating the Z80 encodings" VERBATIM)
set_source_files_properties(src/sound.cpp PROPERTIES OBJECT_DEPENDS ${NGL_Z80_GENERIC})
target_sources(neogeo-launcher PRIVATE ${NGL_Z80_GENERIC})
target_compile_definitions(neogeo-launcher PRIVATE NGL_Z80_AOT_SOURCE="${NGL_Z80_GENERIC}")
target_sources(neogeo-launcher PRIVATE src/z80_game.c)
if(NGL_Z80_GAME_SOURCE)
  get_filename_component(NGL_Z80_GAME_SOURCE "${NGL_Z80_GAME_SOURCE}" ABSOLUTE)
  set_property(SOURCE src/z80_game.c APPEND PROPERTY COMPILE_DEFINITIONS NGL_Z80_GAME_SOURCE="${NGL_Z80_GAME_SOURCE}")
  set_property(SOURCE src/z80_game.c APPEND PROPERTY OBJECT_DEPENDS ${NGL_Z80_GAME_SOURCE})
endif()
if(NOT NGL_REFERENCE_CPUS)
  target_compile_definitions(neogeo-launcher PRIVATE NGL_AOT_ONLY_68K NGL_AOT_ONLY_Z80)
else()
  target_link_libraries(neogeo-launcher PRIVATE musashi)
endif()
find_package(OpenGL REQUIRED)
target_include_directories(neogeo-launcher PRIVATE src src/rt third_party/librashader ${CMAKE_SOURCE_DIR}/third_party/libchdr/deps/miniz-3.1.2 third_party/neogeorecomp/include third_party/dr_libs third_party/libretro ${SDL2_INCLUDE_DIRS} ${CMAKE_SOURCE_DIR}/third_party/chips/chips)
if(WIN32)
  # no console window; UTF-8 code page and icon from the resource file; runtime DLLs of MinGW linked in
  target_sources(neogeo-launcher PRIVATE packaging/windows/neogeo-launcher.rc)
  find_library(NGL_SDL2_IMPLIB NAMES libSDL2.dll.a REQUIRED)       # import library: SDL2.dll ships next to the .exe
  target_link_libraries(neogeo-launcher PRIVATE ymfm chdr-static miniz imgui OpenGL::GL ${NGL_SDL2_IMPLIB} winmm windowscodecs ole32 uuid urlmon)
  target_link_options(neogeo-launcher PRIVATE -mwindows -static)   # only SDL2.dll and system DLLs stay dynamic
  # the controllers of each PSP window (src/pad_link.c): goes into the package as cores/psp_pads.dll and beside PPSSPP as XInput1_4.dll
  add_library(psp_pads SHARED src/pad_link.c src/pad_link.def)
  target_compile_options(psp_pads PRIVATE -Wall -Wextra)
  target_link_options(psp_pads PRIVATE -static)
  set_target_properties(psp_pads PROPERTIES PREFIX "" OUTPUT_NAME psp_pads)
  add_dependencies(neogeo-launcher psp_pads)
else()
  target_link_libraries(neogeo-launcher PRIVATE ymfm chdr-static miniz imgui OpenGL::GL ${CMAKE_DL_LIBS} ${SDL2_LIBRARIES} m)
endif()
target_compile_options(neogeo-launcher PRIVATE -Wall -Wno-unused-function)
# Generated game libraries access runtime symbols (ng_cpu, bus_read*, ...)
set_target_properties(neogeo-launcher PROPERTIES ENABLE_EXPORTS ON)
# installed: bundled libraries (AppImage) in ../lib
set_target_properties(neogeo-launcher PROPERTIES INSTALL_RPATH "\$ORIGIN/../lib")

# --- Static recompiler (68k -> C), based on neogeorecomp (MIT) ----
set(NGR ${CMAKE_SOURCE_DIR}/third_party/neogeorecomp)
# Only the timings are needed by the emitter. Never link the opcode handlers into the translator.
set(NGL_CYCLES ${CMAKE_BINARY_DIR}/m68k_cycles.inc)
add_custom_command(OUTPUT ${NGL_CYCLES}
  COMMAND ${Python3_EXECUTABLE} -IB ${CMAKE_SOURCE_DIR}/tools/m68k_cycles.py
          ${CMAKE_BINARY_DIR}/musashi/m68kops.c ${NGL_CYCLES}
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/m68k_cycles.py ${CMAKE_BINARY_DIR}/musashi/m68kops.c
  VERBATIM)
add_executable(m68krecomp
  ${NGR}/tools/m68krecomp/main.c ${NGR}/tools/m68krecomp/decode.c
  ${NGR}/tools/m68krecomp/emit.c ${NGR}/tools/m68krecomp/recomp.c
  ${NGR}/src/romload.c ${NGL_CYCLES})
target_include_directories(m68krecomp PRIVATE ${MUSASHI} ${CMAKE_BINARY_DIR} ${NGR}/include ${NGR}/src ${NGR}/tools/m68krecomp)
target_link_libraries(m68krecomp PRIVATE m)
if(WIN32)
  target_link_options(m68krecomp PRIVATE -static)
endif()
target_compile_options(m68krecomp PRIVATE -w)

# --- Install (also the layout of an AppImage's usr/) -------------------------
# The background translation needs, besides python3 and a C compiler on the system: m68krecomp, the
# script and the runtime headers that generated code includes.
install(TARGETS neogeo-launcher m68krecomp RUNTIME DESTINATION bin)
set(NGL_SHARE share/neogeo-launcher)
install(DIRECTORY third_party/shaders/ DESTINATION ${NGL_SHARE}/shaders)
install(FILES third_party/fonts/PressStart2P-Regular.ttf third_party/fonts/OFL.txt DESTINATION ${NGL_SHARE}/fonts)
install(PROGRAMS tools/recomp_ngcd.py tools/recomp_z80.py tools/update_launcher.py DESTINATION ${NGL_SHARE}/tools)
install(DIRECTORY tools/limits DESTINATION ${NGL_SHARE}/tools)
install(FILES src/recomp_rt.h src/z80_game.h DESTINATION ${NGL_SHARE}/src)
install(DIRECTORY src/rt/ DESTINATION ${NGL_SHARE}/src/rt)
install(DIRECTORY third_party/neogeorecomp/include/ DESTINATION ${NGL_SHARE}/third_party/neogeorecomp/include)
if(EXISTS ${CMAKE_SOURCE_DIR}/build/deps/librashader/librashader.so)
  install(FILES build/deps/librashader/librashader.so DESTINATION lib/neogeo-launcher)
endif()
