# Nightmare Ned recomp: NITENED.EXE lifted by pcrecomp, hosted by native32.
#
#   python tools\run_lift.py ..\pcrecomp ..\nightned\game\NITENED.EXE
#   cmake -S . -B build -G "Visual Studio 17 2022" -A Win32
#   cmake --build build --config Release
#
# pcrecomp is read from ../pcrecomp unless -DPCRECOMP_DIR=<absolute path> is
# given; a relative one is resolved from the build directory. The README's
# Build section is the full from-nothing recipe.
#
# Then copy build\Release\nedrecomp.exe into the game folder and run it there.
# native32 is MSVC x86 only (its native bridge is inline asm).

cmake_minimum_required(VERSION 3.20)
project(NightmareNedRecomp VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 17)

# Self-contained: link the VC/UCRT statically so nedrecomp.exe has no
# VCRUNTIME140.dll / api-ms-win-crt-* dependency. Under Proton a prefix that
# lacks the VC runtime fails before main ("Library VCRUNTIME140.dll not
# found"), which reads as an instant exit with no window. (Wine 11 ships its
# own vcruntime140/ucrtbase; older Proton wine may not. /MT removes the
# question for every prefix.)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(PCRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../pcrecomp" CACHE PATH
    "Path to a checkout of https://github.com/sp00nznet/pcrecomp")
get_filename_component(PCRECOMP_DIR "${PCRECOMP_DIR}" ABSOLUTE)
set(RT "${PCRECOMP_DIR}/runtime")
if(NOT EXISTS "${RT}/native32/native32.c")
    message(FATAL_ERROR "pcrecomp not found at ${PCRECOMP_DIR} (set -DPCRECOMP_DIR=...)")
endif()

if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Build with MSVC for 32-bit x86: cmake -A Win32")
endif()

file(GLOB GENERATED_SOURCES "src/recomp/gen/recomp_*.c")
if(NOT GENERATED_SOURCES)
    message(FATAL_ERROR "No lifted code in src/recomp/gen. Run tools/run_lift.py first.")
endif()
list(APPEND GENERATED_SOURCES "src/recomp/gen/recomp_dispatch.c")
# tools/run_lift.py adds #include "recomp_funcs.h" and the back-edge yields to
# every generated chunk. Refuse to build a raw lift: it fails with C2371, and
# without the yields it deadlocks on the first level load.
file(STRINGS "src/recomp/gen/recomp_0000.c" _postlift LIMIT_COUNT 1 REGEX "postlift")
file(STRINGS "src/recomp/gen/recomp_0000.c" _funcs_inc LIMIT_COUNT 1 REGEX "recomp_funcs\\.h")
if(NOT _postlift OR NOT _funcs_inc)
    message(FATAL_ERROR "src/recomp/gen has not been post-processed. Run:\n"
                        "  python tools\\run_lift.py --post-only")
endif()

add_executable(nedrecomp
    src/main.c
    src/fixes.c
    src/trace.c
    src/interp.c
    src/rdx_serial.c
    ${RT}/native32/native32.c
    ${RT}/recomp32/image_loader.c
    ${RT}/recomp32/recomp_trace.c
    ${GENERATED_SOURCES}
)

target_include_directories(nedrecomp PRIVATE
    src
    src/recomp/gen
    ${RT}/native32
    ${RT}/recomp32
)

# A 32-bit host maps the game at its own VAs: guest addresses are host addresses.
# How many loop back-edges a lifted thread runs before it offers the machine
# to the game's other threads (loader, sound). pcrecomp's default, 0x10000,
# starved the level loader: a black screen for tens of seconds after the
# intro, and skipping audio. 0x1000 removed both.
set(NED_YIELD_EVERY "0x1000u" CACHE STRING "RECOMP_YIELD_EVERY for the lifted code")

# (Every source defines WIN32_LEAN_AND_MEAN / _CRT_SECURE_NO_WARNINGS itself.)
target_compile_definitions(nedrecomp PRIVATE
    RECOMP_FLAT_MEMORY
    RECOMP_YIELD_EVERY=${NED_YIELD_EVERY}
)

# Noisy-but-benign warnings in generated code (from pcrecomp's template).
target_compile_options(nedrecomp PRIVATE
    /W1 /wd4996 /wd4244 /wd4146 /wd4102 /wd4013 /wd4101 /wd4267 /wd4018
    /bigobj
    $<$<CONFIG:Release>:/O2 /Oi>
)

target_link_options(nedrecomp PRIVATE
    # The game image is mapped at 0x00400000, where an exe is based by
    # default: move the host well out of the way, and keep it fixed.
    /BASE:0x60000000 /DYNAMICBASE:NO /FIXED:NO
    # Small first-thread stack, so it fits below 0x00400000 in the re-launched
    # child (native32_hold_image); lifted code runs on its own 64 MB thread.
    /STACK:262144
    /NXCOMPAT
    /LARGEADDRESSAWARE
)

target_link_libraries(nedrecomp PRIVATE
    kernel32 user32 gdi32 advapi32 shell32 ole32 winmm dbghelp
)
