# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.

cmake_minimum_required(VERSION 3.28)
project(cps2recomp LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif ()

# The release's version (VERSION): online play's two copies must have the same (port/netplay.cpp)
file(STRINGS "${CMAKE_SOURCE_DIR}/VERSION" RECOMP_VERSION LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/VERSION")
# The commit it was built from, for the logs (a test build has the release's VERSION): RECOMP_COMMIT, or git's
set(RECOMP_COMMIT "$ENV{RECOMP_COMMIT}")
if (RECOMP_COMMIT STREQUAL "")
    execute_process(COMMAND git describe --always --dirty --abbrev=8 --match=NONE WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
                    OUTPUT_VARIABLE RECOMP_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
endif ()
if (RECOMP_COMMIT STREQUAL "")
    set(RECOMP_COMMIT "unknown")
endif ()

# Game selection: the game id names a directory under games/ and the generated code under work/
set(GAME "vampire_savior" CACHE STRING "Game id (directory under games/)")
set(GAME_DIR "${CMAKE_SOURCE_DIR}/../games/${GAME}" CACHE PATH "The game's directory (game.cfg, src/)")
set(WORK_DIR "${CMAKE_SOURCE_DIR}/../work/${GAME}" CACHE PATH "Generated code directory")
# Or several games in one build (a list; the release scripts'): the toolkit is compiled once for all of them, each
# game's folder in GAMES_ROOT and its generated code in WORK_ROOT
set(GAMES "" CACHE STRING "Several game ids, built together (in place of GAME)")
set(GAMES_ROOT "${CMAKE_SOURCE_DIR}/games" CACHE PATH "With GAMES: where the games' directories are")
set(WORK_ROOT "${CMAKE_SOURCE_DIR}/work" CACHE PATH "With GAMES: where their generated code is")

# (macOS: 3.4.16 or later. 3.4.14's Metal GPU device takes a frame's fence still being worked on for one signalled, so
# after the first frames every picture is skipped and the window stays black while the game runs and sounds)
option(AG_CPS_PILOT "Build the standalone Arcade Games interpreter modules (Windows ZIP-only pilot)" OFF)
if (AG_CPS_PILOT)
    if (NOT WIN32 OR NOT GAMES)
        message(FATAL_ERROR "The Arcade Games pilot requires Windows and -DGAMES=<ids of scripts/pilot_titles.txt>")
    endif ()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    # Isolated from any developer work/ directory containing translated game code.
    set(WORK_ROOT "${CMAKE_CURRENT_BINARY_DIR}/ag-interpreter")
    set(AG_TITLES "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/pilot_titles.txt")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${AG_TITLES}" tools/gamecfg.py)
    foreach (game ${GAMES})
        # (only a reviewed title gets a module; its interface version is the list's)
        file(STRINGS "${AG_TITLES}" line REGEX "^${game} *[|]")
        if (NOT line MATCHES "^${game} *[|][^|]+[|][^|]+[|] *([0-9]+) *[|]")
            message(FATAL_ERROR "${game} is not in scripts/pilot_titles.txt")
        endif ()
        set(AG_VERSION_${game} "${CMAKE_MATCH_1}")
        file(MAKE_DIRECTORY "${WORK_ROOT}/${game}/gen")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS games/${game}/game.cfg)
        execute_process(COMMAND "${Python3_EXECUTABLE}" -B tools/gamecfg.py --header
                        "${WORK_ROOT}/${game}/gen/game_info.h" ${game}
                        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" COMMAND_ERROR_IS_FATAL ANY)
    endforeach ()
endif ()

if (APPLE)
    find_package(SDL3 3.4.16 REQUIRED CONFIG)
else ()
    find_package(SDL3 REQUIRED CONFIG)
endif ()
find_package(ZLIB REQUIRED)

set(MACHINE_SOURCES
    video/video.cpp video/native.cpp video/native_render.cpp
    sound/z80.cpp sound/qsound.cpp sound/driver.cpp sound/okim6295.cpp third_party/ymfm_opm.cpp
    machine/m68k.cpp machine/machine.cpp machine/cps1_sound.cpp machine/sound_board.cpp machine/soundtrack.cpp machine/eeprom.cpp machine/romset.cpp machine/cps2crypt.cpp machine/kabuki.cpp
    runtime/recomp.cpp runtime/recomp_z80.cpp
)
# (recomp-common/: the code the recomp ports share, a copy of recomp-common's; tools/sync-common.sh)
# The toolkit: what every game's program has, compiled the same for every game (it includes nothing of a game's), so
# once for all the games of a build. Only the few files below that take the game's own headers (game_info.h, the
# game's family.h and features) are compiled for each game, with its sources and its translated code.
set(TOOLKIT_SOURCES port/movie.cpp port/scene.cpp port/video_record.cpp port/gpu_picture.cpp recomp-common/arcade_screen.cpp port/present.cpp port/lobby_card.cpp port/bezel.cpp port/shading.cpp port/zoom.cpp port/menu.cpp port/hud.cpp port/soundtrack.cpp recomp-common/launcher/src/online.cpp recomp-common/launcher/src/run_program.cpp port/decoders.cpp recomp-common/menu.cpp recomp-common/settings.cpp runtime/game.cpp runtime/board.cpp runtime/spare.cpp runtime/beside.cpp runtime/wide_tests.cpp runtime/wide_text.cpp runtime/guest.cpp fight/frames.cpp fight/training.cpp fight/colours.cpp fight/colour_editor.cpp fight/battle.cpp fight/court.cpp fight/alternative.cpp fight/session.cpp fight/tag.cpp fight/marvel.cpp fight/guest_stages.cpp beat/modes.cpp beat/model.cpp model/model.cpp shmup/modes.cpp ${MACHINE_SOURCES})
# (port/host_say.cpp and port/lobby_card.cpp: ArcadeRecomp additions, the host's say in who plays, and the lobby)
set(PORT_SOURCES port/main.cpp port/match_replay.cpp port/frontend_sdl.cpp port/touch.cpp port/netplay.cpp port/host_say.cpp video/lifts.cpp)

# (the sound files' decoders, third_party/, are other projects' code, compiled as they are)
set_source_files_properties(port/decoders.cpp PROPERTIES COMPILE_OPTIONS "-w")
# (ymfm's published YM2151 implementation for the classic CPS-1 sound board)
set_source_files_properties(third_party/ymfm_opm.cpp PROPERTIES COMPILE_OPTIONS "-w")

# The video recording's encoders (port/video_record.h), other projects' code compiled as it is: minih264 (H.264) and
# minimp4 (the MP4 file), CC0, in third_party/ and compiled by port/encoders*.c; and FAAC 2.2 (AAC), LGPL-2.1,
# downloaded (its release's archive, checked against its SHA-256) and compiled with port/faac_config.h: its plain C
# quantizer only, the SSE2 one left out, so that it is the same everywhere
include(FetchContent)
FetchContent_Declare(faac
    URL https://github.com/knik0/faac/archive/refs/tags/faac-2.2.tar.gz
    URL_HASH SHA256=a93963573907c83e26e8cfabbf80d3a9c360f06ea4ecf1ea6cb74a202494d8d9
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(faac) # (its sources only: it has no CMakeLists.txt, and its own build, meson's, is not used)
file(GLOB FAAC_SOURCES "${faac_SOURCE_DIR}/libfaac/*.c")
list(REMOVE_ITEM FAAC_SOURCES "${faac_SOURCE_DIR}/libfaac/quantize_sse.c")
add_library(video_encoders STATIC port/encoders.c port/encoders_mp4.c ${FAAC_SOURCES})
target_include_directories(video_encoders PUBLIC third_party "${faac_SOURCE_DIR}/include" PRIVATE "${faac_SOURCE_DIR}/libfaac")
# (minih264's colour description on, and its scalable video off: minih264e.h)
target_compile_definitions(video_encoders PRIVATE H264E_VUI_BT709=1 H264E_SVC_API=0 NDEBUG)
target_compile_options(video_encoders PRIVATE -w -include "${CMAKE_CURRENT_SOURCE_DIR}/port/faac_config.h")
set_target_properties(video_encoders PROPERTIES POSITION_INDEPENDENT_CODE ON)
if (UNIX AND NOT APPLE)
    target_link_libraries(video_encoders PRIVATE m)
endif ()

# Switchres (GPL-2.0-or-later, Antonio Giner and others), the modes made for an arcade monitor at the board's exact rate
# (recomp-common/arcade_screen.h): downloaded and linked in statically on Windows by recomp-common's switchres.cmake
include(recomp-common/switchres.cmake)
# (the ROM sets' .zip, .7z and .rar reader, recomp-common/archive.h)
include(recomp-common/archive.cmake)

# (macOS: handing the front to the launcher, port/front_macos.mm)
if (APPLE)
    enable_language(OBJCXX)
    list(APPEND TOOLKIT_SOURCES port/front_macos.mm)
endif ()
# (Android: a library, which the game's activity loads and calls the main of: android/, tools/release/android.sh)
if (ANDROID)
    list(APPEND TOOLKIT_SOURCES port/android.cpp)
endif ()

# What every target here is built with: the toolkit's folders, the libraries, the warnings and the char's sign
function(cps2recomp_setup target)
    target_include_directories(${target} PRIVATE runtime port machine fight beat model shmup)
    target_link_libraries(${target} PRIVATE SDL3::SDL3 ZLIB::ZLIB recomp_archive video_encoders)
    if (APPLE)
        target_link_libraries(${target} PRIVATE "-framework AppKit")
    endif ()
    if (ANDROID)
        target_link_libraries(${target} PRIVATE log)
    endif ()
    if (WIN32)
        target_link_libraries(${target} PRIVATE ws2_32 iphlpapi) # (online play's socket, and this machine's addresses)
        # (online play's requests made with WinHTTP, not a hidden curl.exe, which antivirus programs take for a
        # downloader: recomp-common/launcher/src/winhttp_curl.h)
        target_link_libraries(${target} PRIVATE winhttp)
        target_compile_definitions(${target} PRIVATE RECOMP_WINHTTP=1)
    endif ()
    recomp_switchres(${target})
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-unused-label -Wno-unused-variable -Wno-parentheses-equality)
    # (a char is signed, as on x86 and Apple's ARM, also on Linux ARM64, whose own is unsigned: every build does the
    # same sums)
    target_compile_options(${target} PRIVATE -fsigned-char)
endfunction()

# The toolkit's objects, linked whole into each game's program (an object library: nothing in it is left out for
# seeming unused, as a static library's members would be); and the check build's (CPS2RECOMP_CHECK), only when a
# game's check build is asked for
add_library(cps2recomp_toolkit OBJECT ${TOOLKIT_SOURCES})
add_library(cps2recomp_toolkit_check OBJECT EXCLUDE_FROM_ALL ${TOOLKIT_SOURCES})
target_compile_definitions(cps2recomp_toolkit_check PRIVATE CPS2RECOMP_CHECK)
foreach (toolkit cps2recomp_toolkit cps2recomp_toolkit_check)
    cps2recomp_setup(${toolkit})
    if (ANDROID)
        set_target_properties(${toolkit} PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif ()
endforeach ()

# A game's program: its own sources (features, routines replaced by hand-written C++) and those of the games it
# shares sources with, its translated code, the few files that take its headers, and the toolkit
function(cps2recomp_game GAME GAME_DIR WORK_DIR)
    # Translated game code: work/<game>/gen/native_*.cpp, written by tools/recomp.py.
    # Without it the game still builds and runs everything in the interpreter.
    file(GLOB GEN_SOURCES CONFIGURE_DEPENDS "${WORK_DIR}/gen/native_*.cpp")
    if (GEN_SOURCES)
        message(STATUS "cps2recomp: ${GAME}: translated code found in ${WORK_DIR}/gen")
    else ()
        message(STATUS "cps2recomp: ${GAME}: no translated code yet (interpreter only)")
        set(GEN_SOURCES runtime/no_blocks.cpp)
    endif ()
    # The sound driver translated: work/<game>/gen/z80_*.cpp, written by tools/recompz80.py
    file(GLOB GEN_Z80_SOURCES CONFIGURE_DEPENDS "${WORK_DIR}/gen/z80_*.cpp")
    if (NOT GEN_Z80_SOURCES)
        set(GEN_Z80_SOURCES runtime/no_z80_blocks.cpp)
    endif ()
    # The game's own sources; without any, nothing is added
    file(GLOB GAME_SOURCES CONFIGURE_DEPENDS "${GAME_DIR}/src/*.cpp")
    # ... and those of the games it shares sources with (game.cfg's "sources": another game made from the same program,
    # whose sources name its places as At(0x...); the game's own family.h, in its folder, says where they are in it)
    set(GAME_INCLUDES "")
    file(STRINGS "${GAME_DIR}/game.cfg" GAME_SHARES REGEX "^sources[ \t]*=")
    if (GAME_SHARES)
        string(REGEX REPLACE "^sources[ \t]*=[ \t]*" "" GAME_SHARES "${GAME_SHARES}")
        separate_arguments(GAME_SHARES)
        foreach (other ${GAME_SHARES})
            file(GLOB shared CONFIGURE_DEPENDS "${GAME_DIR}/../${other}/src/*.cpp")
            list(APPEND GAME_SOURCES ${shared})
            list(APPEND GAME_INCLUDES "${GAME_DIR}/../${other}/src") # (for the game's own sources, which use them)
            message(STATUS "cps2recomp: ${GAME}: the sources of ${other} too")
        endforeach ()
    endif ()
    if (NOT GAME_SOURCES)
        set(GAME_SOURCES runtime/no_game.cpp)
    endif ()
    set(OWN ${PORT_SOURCES} ${GAME_SOURCES} ${GEN_SOURCES} ${GEN_Z80_SOURCES})
    # The game on cps2recomp's machine (machine/); classic CPS-1 uses the credited ymfm YM2151 library.
    # (Android: a library, which the game's activity loads and calls the main of)
    if (AG_CPS_PILOT)
        if (NOT "${GEN_SOURCES}" STREQUAL "runtime/no_blocks.cpp" OR
            NOT "${GEN_Z80_SOURCES}" STREQUAL "runtime/no_z80_blocks.cpp")
            message(FATAL_ERROR "Unexpected generated code in interpreter-only pilot")
        endif ()
        add_library(${GAME} MODULE ${OWN} $<TARGET_OBJECTS:cps2recomp_toolkit>)
        target_compile_definitions(${GAME} PRIVATE AG_CPS_MODULE=ag_${GAME}_run_v${AG_VERSION_${GAME}} SDL_MAIN_HANDLED)
        set_target_properties(${GAME} PROPERTIES PREFIX "" OUTPUT_NAME "ag-${GAME}-v${AG_VERSION_${GAME}}")
    elseif (ANDROID)
        add_library(${GAME} SHARED ${OWN} $<TARGET_OBJECTS:cps2recomp_toolkit>)
    else ()
        add_executable(${GAME} ${OWN} $<TARGET_OBJECTS:cps2recomp_toolkit>)
    endif ()
    # The check build ('make check-blocks'): the same, with every translated block run beside the interpreter
    # and compared (runtime/recomp.cpp)
    add_executable(${GAME}-check EXCLUDE_FROM_ALL ${OWN} $<TARGET_OBJECTS:cps2recomp_toolkit_check>)
    target_compile_definitions(${GAME}-check PRIVATE CPS2RECOMP_CHECK)
    # (on Windows the game is a windowed program: no console window opens beside it, whether the launcher starts it
    # or a double click does)
    if (WIN32 AND NOT AG_CPS_PILOT)
        set_target_properties(${GAME} PROPERTIES WIN32_EXECUTABLE ON)
        # (what the program is, whose and which version, and its manifest: port/windows/)
        file(STRINGS "${GAME_DIR}/game.cfg" GAME_NAME_LINE REGEX "^name *=" LIMIT_COUNT 1)
        string(REGEX REPLACE "^name *= *" "" GAME_FULL_NAME "${GAME_NAME_LINE}")
        recomp_windows_resources(${GAME} ${GAME} "${GAME_FULL_NAME}" "${RECOMP_VERSION}")
    endif ()
    foreach (target ${GAME} ${GAME}-check)
        cps2recomp_setup(${target})
        target_include_directories(${target} PRIVATE "${WORK_DIR}/gen" "${GAME_DIR}" ${GAME_INCLUDES})
    endforeach ()
endfunction()

if (WIN32)
    include(port/windows/resources.cmake)
endif ()
if (GAMES)
    foreach (game ${GAMES})
        cps2recomp_game(${game} "${GAMES_ROOT}/${game}" "${WORK_ROOT}/${game}")
    endforeach ()
else ()
    cps2recomp_game(${GAME} "${GAME_DIR}" "${WORK_DIR}")
endif ()
# The version and the commit go to the one file that says them (online play's hello and log), not to every file:
# as every file's flags they changed the command line of all of them with each commit, so ninja built everything
# again and ccache's direct mode never hit (only its slower preprocessed mode did)
set_source_files_properties(port/netplay.cpp PROPERTIES COMPILE_DEFINITIONS
    "RECOMP_VERSION=\"${RECOMP_VERSION}\";RECOMP_COMMIT=\"${RECOMP_COMMIT}\"")
