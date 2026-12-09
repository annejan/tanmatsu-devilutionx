# DevilutionX (Diablo and Hellfire) as an ESP-IDF component.
#
# The game comes from the devilutionx/ submodule (tag 1.5.5), unchanged.
# The libraries that upstream downloads at configure time (FetchContent) are
# submodules in 3rdparty/, pinned to the commits upstream's 3rdParty/*.cmake
# files ask for. The game's source list is read from upstream's own
# Source/CMakeLists.txt, so that a submodule bump picks up added or removed
# files. The options are those of upstream's RG99 build (32 MiB of RAM):
# SDL 1.2, no network, 8-bit video drawn straight into the video surface.
#
# shim/ has the SDL 1.2 headers (from sdl12-compat) and port/ implements the
# part of SDL 1.2 that the game uses on top of the badge.

set(DVX ${CMAKE_CURRENT_LIST_DIR}/devilutionx)
set(SRC ${DVX}/Source)
set(TP ${CMAKE_CURRENT_LIST_DIR}/3rdparty)
set(GEN ${CMAKE_CURRENT_BINARY_DIR}/generated)

if(NOT EXISTS ${SRC}/diablo.cpp OR NOT EXISTS ${TP}/libmpq/libmpq/mpq.c)
    message(FATAL_ERROR "DevilutionX or one of its libraries is missing. Run: git submodule update --init")
endif()

# Read upstream's "set(libdevilutionx_SRCS ...)" list.
file(READ ${SRC}/CMakeLists.txt upstream_cmake)
string(REGEX MATCH "set\\(libdevilutionx_SRCS[ \t\r\n]+([^)]*)\\)" _ "${upstream_cmake}")
string(REGEX REPLACE "[ \t\r\n]+" ";" game_rel "${CMAKE_MATCH_1}")
list(FILTER game_rel INCLUDE REGEX "\\.cpp$")
if(NOT game_rel)
    message(FATAL_ERROR "Could not read libdevilutionx_SRCS from ${SRC}/CMakeLists.txt")
endif()
# What upstream adds for these options (Source/CMakeLists.txt): MPQ support,
# SDL 1.2, sound. main.cpp holds main(), started by port/dvx_tanmatsu.cpp.
list(APPEND game_rel
    mpq/mpq_reader.cpp
    mpq/mpq_sdl_rwops.cpp
    mpq/mpq_writer.cpp
    encrypt.cpp
    utils/sdl2_to_1_2_backports.cpp
    effects.cpp
    engine/sound.cpp
    utils/push_aulib_decoder.cpp
    utils/soundsample.cpp
    main.cpp
)
list(TRANSFORM game_rel PREPEND ${SRC}/ OUTPUT_VARIABLE game_srcs)

# Upstream's Source/CMakeLists.txt writes config.h with the version.
file(STRINGS ${DVX}/VERSION dvx_version LIMIT_COUNT 1)
string(REGEX MATCH "^([0-9]+)\\.([0-9]+)\\.([0-9]+)" _ "${dvx_version}")
file(MAKE_DIRECTORY ${GEN}/game ${GEN}/aulib)
file(WRITE ${GEN}/game/config.h.new
"#pragma once
#define PROJECT_NAME \"DevilutionX\"
#define PROJECT_VERSION \"${dvx_version}\"
#define PROJECT_VERSION_MAJOR ${CMAKE_MATCH_1}
#define PROJECT_VERSION_MINOR ${CMAKE_MATCH_2}
#define PROJECT_VERSION_PATCH ${CMAKE_MATCH_3}
")
configure_file(${GEN}/game/config.h.new ${GEN}/game/config.h COPYONLY)

# Libraries, built as upstream's 3rdParty/*/CMakeLists.txt build them.
set(PKW ${DVX}/3rdParty/PKWare)
set(pkware_srcs ${PKW}/explode.cpp ${PKW}/implode.cpp)

set(libmpq_srcs
    ${TP}/libmpq/libmpq/common.c
    ${TP}/libmpq/libmpq/explode.c
    ${TP}/libmpq/libmpq/extract.c
    ${TP}/libmpq/libmpq/huffman.c
    ${TP}/libmpq/libmpq/mpq.c
    ${TP}/libmpq/libmpq/wave.c
)

set(smacker_srcs
    ${TP}/libsmackerdec/src/BitReader.cpp
    ${TP}/libsmackerdec/src/FileStream.cpp
    ${TP}/libsmackerdec/src/LogError.cpp
    ${TP}/libsmackerdec/src/SmackerDecoder.cpp
)

# SDL_audiolib with what upstream switches on (3rdParty/SDL_audiolib): the
# dr_wav and dr_mp3 decoders and the Speex resampler, no exceptions.
set(AU ${TP}/SDL_audiolib)
set(aulib_srcs
    ${AU}/src/aulib.cpp
    ${AU}/src/Decoder.cpp
    ${AU}/src/DecoderDrmp3.cpp
    ${AU}/src/DecoderDrwav.cpp
    ${AU}/src/dr_mp3.c
    ${AU}/src/dr_wav.c
    ${AU}/src/Processor.cpp
    ${AU}/src/Resampler.cpp
    ${AU}/src/ResamplerSpeex.cpp
    ${AU}/src/sampleconv.cpp
    ${AU}/src/SdlMutex.cpp
    ${AU}/src/Stream.cpp
    ${AU}/src/stream_p.cpp
    ${AU}/src/missing/sdl_load_file_rw.c
    ${AU}/src/missing/sdl_rwsize.c
    ${AU}/3rdparty/speex_resampler/resample.c
)
set(USE_DEC_DRWAV 1)
set(USE_DEC_DRMP3 1)
set(HAVE_STD_CLAMP 1)
configure_file(${AU}/aulib_config.h.in ${GEN}/aulib/aulib_config.h)
file(STRINGS ${AU}/CMakeLists.txt aulib_project REGEX "^project\\(")
string(REGEX MATCH "VERSION ([0-9]+)\\.([0-9]+)\\.([0-9]+)" _ "${aulib_project}")
set(PROJECT_VERSION_MAJOR ${CMAKE_MATCH_1})
set(PROJECT_VERSION_MINOR ${CMAKE_MATCH_2})
set(PROJECT_VERSION_PATCH ${CMAKE_MATCH_3})
set(PROJECT_VERSION ${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3})
configure_file(${AU}/aulib_version.h.in ${GEN}/aulib/aulib_version.h)
# What CMake's GenerateExportHeader writes for a static library.
file(WRITE ${GEN}/aulib/aulib_export.h.new
"#pragma once
#define AULIB_EXPORT
#define AULIB_NO_EXPORT
#define AULIB_DEPRECATED __attribute__((__deprecated__))
#define AULIB_DEPRECATED_EXPORT AULIB_EXPORT AULIB_DEPRECATED
")
configure_file(${GEN}/aulib/aulib_export.h.new ${GEN}/aulib/aulib_export.h COPYONLY)

# fmt, compiled (upstream links it as a library), zlib and bzip2 for libmpq.
set(fmt_srcs ${TP}/fmt/src/format.cc)
set(zlib_srcs
    ${TP}/zlib/adler32.c ${TP}/zlib/compress.c ${TP}/zlib/crc32.c ${TP}/zlib/deflate.c
    ${TP}/zlib/infback.c ${TP}/zlib/inffast.c ${TP}/zlib/inflate.c ${TP}/zlib/inftrees.c
    ${TP}/zlib/trees.c ${TP}/zlib/uncompr.c ${TP}/zlib/zutil.c
)
set(bzip2_srcs
    ${TP}/bzip2/blocksort.c ${TP}/bzip2/bzlib.c ${TP}/bzip2/compress.c ${TP}/bzip2/crctable.c
    ${TP}/bzip2/decompress.c ${TP}/bzip2/huffman.c ${TP}/bzip2/randtable.c
)

set(lib_srcs ${pkware_srcs} ${libmpq_srcs} ${smacker_srcs} ${aulib_srcs} ${fmt_srcs} ${zlib_srcs} ${bzip2_srcs})

# The platform layer, and the pieces shared with the other Tanmatsu ports
# (display.c, audio_out.c, sdlog.c, crashlog.c, usb_mouse.c).
set(port_srcs
    port/audio_out.c
    port/crashlog.c
    port/display.c
    port/dvx_tanmatsu.cpp
    port/panel_refresh.c
    port/sdl12_audio.c
    port/sdl12_core.c
    port/sdl12_events.c
    port/sdl12_thread.c
    port/sdl12_video.c
    port/sdlog.c
    port/usb_mouse.c
)

idf_component_register(
    SRCS ${game_srcs} ${lib_srcs} ${port_srcs}
    INCLUDE_DIRS port
    PRIV_INCLUDE_DIRS shim
    PRIV_REQUIRES badge-bsp badge_hid esp_driver_i2s esp_driver_ppa esp_lcd esp_mm esp_pm esp_timer esp_app_format pthread
    LDFRAGMENTS linker.lf
)

# Include folders. The game's own folder holds names such as options.h,
# control.h and config.h: give it as -iquote, for #include "..." only, so
# that no ESP-IDF header finds them.
target_include_directories(${COMPONENT_LIB} PRIVATE
    ${TP}/fmt/include
    ${TP}/zlib
    ${TP}/bzip2
    ${TP}/libmpq
    ${TP}/libsmackerdec/include
    ${TP}/simpleini
    ${AU}/include
    ${GEN}/aulib
    ${DVX}/3rdParty/tl
    ${DVX}/3rdParty/hoehrmann_utf8
    ${PKW}
)
set_property(SOURCE ${game_srcs} APPEND PROPERTY COMPILE_OPTIONS -iquote${SRC} -I${GEN}/game)
# libmpq's own config.h, which must not meet the game's.
set_property(SOURCE ${libmpq_srcs} APPEND PROPERTY COMPILE_OPTIONS -iquote${DVX}/3rdParty/libmpq)
set_property(SOURCE ${aulib_srcs} APPEND PROPERTY COMPILE_OPTIONS
    -iquote${AU}/src -I${AU}/src -I${AU}/3rdparty/speex_resampler -I${AU}/3rdparty/dr_libs)
set_property(SOURCE ${aulib_srcs} APPEND PROPERTY COMPILE_DEFINITIONS
    OUTSIDE_SPEEX RANDOM_PREFIX=SDL_audiolib SPX_RESAMPLE_EXPORT= AULIB_STATIC_DEFINE)

# The game's options (CMake/Definitions.cmake upstream). Most come from
# upstream's RG99 build (CMake/platforms/rg99.cmake): 32 MiB of RAM.
set(game_defs
    USE_SDL1
    NONET
    DISABLE_TCP
    DISABLE_ZERO_TIER
    DISABLE_DEMOMODE
    # Not UNPACKED_SAVES, as upstream's RG99 build has it: in 1.5.5 nothing
    # makes the save folder, and a new hero cannot be saved. The MPQ saves
    # (mpq/mpq_writer.cpp) make their folder, and are the PC's format.
    PREFILL_PLAYER_NAME
    DEVILUTIONX_RESAMPLER_SPEEX
    DEVILUTIONX_DEFAULT_RESAMPLER=Speex
    # 128 KiB, in PSRAM. Switching it off does not build in 1.5.5
    # (primitive_render.cpp).
    DEVILUTIONX_PALETTE_TRANSPARENCY_BLACK_16_LUT
    # The game's own rate: no resampling. The codec runs at this rate.
    DEFAULT_AUDIO_SAMPLE_RATE=22050
    DEFAULT_AUDIO_CHANNELS=2
    DEFAULT_AUDIO_BUFFER_SIZE=1024
    DEFAULT_AUDIO_RESAMPLING_QUALITY=2
    # The panel's own size: no black bars, more of the dungeon. About 30
    # fps in town; 640x480 (about 40) is in Settings > Graphics.
    DEFAULT_WIDTH=800
    DEFAULT_HEIGHT=480
    # 8-bit video, and the game draws straight into the video surface: no
    # second 640x480 surface and no copy (port/sdl12_video.c).
    SDL1_VIDEO_MODE_BPP=8
    SDL1_VIDEO_MODE_FLAGS=SDL_HWSURFACE
    SDL1_FORCE_SVID_VIDEO_MODE=1
    SDL1_FORCE_DIRECT_RENDER=1
    # The badge keys as a gamepad (port/sdl12_events.c turns the badge's
    # keys into these SDL keys). Upstream's handheld builds do the same.
    HAS_KBCTRL=1
    DEVILUTIONX_GAMEPAD_TYPE=Generic
    KBCTRL_BUTTON_DPAD_LEFT=SDLK_LEFT
    KBCTRL_BUTTON_DPAD_RIGHT=SDLK_RIGHT
    KBCTRL_BUTTON_DPAD_UP=SDLK_UP
    KBCTRL_BUTTON_DPAD_DOWN=SDLK_DOWN
    # Left space: attack, talk, OK
    KBCTRL_BUTTON_A=SDLK_LCTRL
    # Middle space: pick up, open
    KBCTRL_BUTTON_X=SDLK_SPACE
    # Right space: cast the spell
    KBCTRL_BUTTON_Y=SDLK_LALT
    # Backspace: choose the spell, back in the menus
    KBCTRL_BUTTON_B=SDLK_BACKSPACE
    # [ and ]: health and mana potion from the belt
    KBCTRL_BUTTON_LEFTSHOULDER=SDLK_LEFTBRACKET
    KBCTRL_BUTTON_RIGHTSHOULDER=SDLK_RIGHTBRACKET
    KBCTRL_BUTTON_START=SDLK_RETURN
    KBCTRL_BUTTON_BACK=SDLK_BACKQUOTE
)
set_property(SOURCE ${game_srcs} APPEND PROPERTY COMPILE_DEFINITIONS ${game_defs})

# Upstream's code is not ours to fix: no warnings for it.
set_property(SOURCE ${game_srcs} ${lib_srcs} APPEND PROPERTY COMPILE_OPTIONS -w)

# Upstream builds the game as C++20.
foreach(src ${game_srcs} ${smacker_srcs} ${pkware_srcs} ${aulib_srcs} ${fmt_srcs} port/dvx_tanmatsu.cpp)
    if(src MATCHES "\\.(cpp|cc)$")
        set_property(SOURCE ${src} APPEND PROPERTY COMPILE_OPTIONS -std=gnu++20 -fno-rtti)
    endif()
endforeach()

target_compile_options(${COMPONENT_LIB} PRIVATE -O2)

# main() is upstream's entry; ESP-IDF's is app_main(). port/dvx_tanmatsu.cpp
# starts devilutionx_main() on a task.
set_property(SOURCE ${SRC}/main.cpp APPEND PROPERTY COMPILE_DEFINITIONS main=devilutionx_main)

# exit() goes back to the launcher. SDL_GetBasePath() (upstream's SDL 1.2
# backport reads /proc) gives the game's folder on the card. The panel
# driver's callbacks go through port/panel_refresh.c, for the refresh signal.
foreach(sym exit SDL_GetBasePath esp_lcd_dpi_panel_register_event_callbacks)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${sym}")
endforeach()
# Keep a crash report for the next run (port/crashlog.c)
if(NOT DVX_RELEASE)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
endif()
