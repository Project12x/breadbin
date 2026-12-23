cmake_minimum_required(VERSION 3.22)
project(Breadbin VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# CPM for dependency management
set(CPM_DOWNLOAD_VERSION 0.43.2)
if(NOT EXISTS "${CMAKE_BINARY_DIR}/cmake/CPM.cmake")
    file(DOWNLOAD
        "https://github.com/cpm-cmake/CPM.cmake/releases/download/v${CPM_DOWNLOAD_VERSION}/CPM.cmake"
        "${CMAKE_BINARY_DIR}/cmake/CPM.cmake"
    )
endif()
include(${CMAKE_BINARY_DIR}/cmake/CPM.cmake)

# JUCE 9.0.6, pinned to the release tag commit (verified 2026-11-26).
# Upstream: https://github.com/juce-framework/JUCE @ 654bdbc7a9db0dae90849b44abe91f339e9f0768
# Reuse mode: dependency. Breadbin selects JUCE's AGPLv3 option because the project
# directly compiles GPL-2.0-or-later libsidplayfp/reSIDfp; the combined work is AGPL-3.0-only.
# BREAKING_CHANGES.md 9.0.1-9.0.6 reviewed: none touch APIs Breadbin uses.
CPMAddPackage(
    NAME JUCE
    GIT_TAG 654bdbc7a9db0dae90849b44abe91f339e9f0768
    GITHUB_REPOSITORY juce-framework/JUCE
    OPTIONS
        "JUCE_BUILD_EXTRAS OFF"
        "JUCE_BUILD_EXAMPLES OFF"
)

# melatonin_blur (frosted-glass blur, MIT). JUCE module — fetch into a folder literally named
# "melatonin_blur" so juce_add_module finds melatonin_blur.h (CPM's "-src" suffix breaks that).
# Pinned to main @ fcc18578 (2026-05-25, verified 2026-11-26): v1.4 (2024-10) predates the
# Direct2D-aware caching and stroked-path transform fixes that JUCE 8+/9's Windows renderer needs.
include(FetchContent)
FetchContent_Declare(melatonin_blur
    GIT_REPOSITORY https://github.com/sudara/melatonin_blur.git
    GIT_TAG fcc18578d9db3f9400c74ee1bb2eb1070ee959f9
    SOURCE_DIR "${CMAKE_BINARY_DIR}/melatonin_blur")
FetchContent_MakeAvailable(melatonin_blur)

# libsidplayfp 3.1.2 (player engine) + libresidfp 1.3.0 (reSIDfp, split out of libsidplayfp in 3.0).
# Release tarballs (not git) because they ship the pre-built 6502 .bin drivers. Verified 2026-11-26:
#   https://github.com/libsidplayfp/libsidplayfp/releases/tag/v3.1.2  GPL-2.0-or-later
#   https://github.com/libsidplayfp/libresidfp/releases/tag/v1.3.0    GPL-2.0-or-later
# Reuse mode: dependency (sources compiled into the static breadbin_sid target below).
CPMAddPackage(
    NAME libsidplayfp
    VERSION 3.1.2
    URL https://github.com/libsidplayfp/libsidplayfp/releases/download/v3.1.2/libsidplayfp-3.1.2.tar.gz
    URL_HASH SHA256=6d16c20e523ac4d3e385531dafe247a830b59bcb4eb73a557f15cf4e7ae6da84
    DOWNLOAD_ONLY YES
)
CPMAddPackage(
    NAME libresidfp
    VERSION 1.3.0
    URL https://github.com/libsidplayfp/libresidfp/releases/download/v1.3.0/libresidfp-1.3.0.tar.gz
    URL_HASH SHA256=6de8880dcfc11b993107f71b538262f08ae07fd0e595297ce776f641b5435b38
    DOWNLOAD_ONLY YES
)

# ghostmoon-oss (MIT + LGPL-2.1 per file), pinned so the build is reproducible without a local
# checkout. Upstream: https://github.com/Project12x/ghostmoongpl @ 4a214505 (master, 2026-06-10).
# For live co-development set GHOSTMOON_OSS_DIR to a local checkout; it then takes precedence.
set(GHOSTMOON_OSS_DIR "" CACHE PATH "Optional local ghostmoon-oss checkout (overrides the pin)")
if(GHOSTMOON_OSS_DIR)
    add_subdirectory("${GHOSTMOON_OSS_DIR}" "${CMAKE_BINARY_DIR}/ghostmoon_oss-build")
else()
    CPMAddPackage(
        NAME ghostmoon_oss
        GITHUB_REPOSITORY Project12x/ghostmoongpl
        GIT_TAG 4a214505bdf31d6de25c3533d524973846da3c1a
        OPTIONS "GHOSTMOON_OSS_BUILD_TESTS OFF"
    )
endif()

set(GHOSTMOON_TOOLS_INCLUDE_DIR "D:/Code/ghostmoon/tools/include"
    CACHE PATH "Path to ghostmoon profiling/test tool headers")

# --- SID emulation: reSIDfp + libsidplayfp compiled once into a static library ---
# The autotools .in templates are generated here instead of hand-maintained stubs.
set(RESIDFP_DIR "${libresidfp_SOURCE_DIR}/src")
set(SID_GEN_DIR "${CMAKE_BINARY_DIR}/sid_generated")
option(BREADBIN_TYPED_FILTER "Specialize the pinned SID filter for each chip" ON)
option(BREADBIN_SIMD_FIR "Use runtime-dispatched AVX2 sinc convolution on MSVC x64" ON)
set(SID_AVX2 OFF)
if(BREADBIN_SIMD_FIR AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND
   CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
    set(SID_AVX2 ON)
endif()
if(BREADBIN_TYPED_FILTER OR SID_AVX2)
    include(cmake/SidFilter.cmake)
endif()
set(PACKAGE_VERSION "1.3.0")
set(RESIDFP_BRANCH_HINTS 0)
set(HAVE_BUILTIN_EXPECT 0)
set(RESIDFP_INLINING 1)
set(RESIDFP_INLINE inline)
configure_file("${RESIDFP_DIR}/siddefs-fp.h.in" "${SID_GEN_DIR}/siddefs-fp.h" @ONLY)
set(LIB_MAJOR 1)
set(LIB_MINOR 3)
set(LIB_LEVEL 0)
configure_file("${RESIDFP_DIR}/residfp/sidversion.h.in" "${SID_GEN_DIR}/residfp/sidversion.h" @ONLY)
set(LIB_MAJOR 3)
set(LIB_MINOR 1)
set(LIB_LEVEL 2)
configure_file("${libsidplayfp_SOURCE_DIR}/src/sidplayfp/sidversion.h.in"
               "${SID_GEN_DIR}/sidplayfp/sidversion.h" @ONLY)

file(GLOB RESIDFP_SOURCES
    "${RESIDFP_DIR}/*.cpp"
    "${RESIDFP_DIR}/version.cc"
    "${RESIDFP_DIR}/resample/*.cpp"
    "${RESIDFP_DIR}/residfp/residfp.cpp"
)
list(FILTER RESIDFP_SOURCES EXCLUDE REGEX "test\\.cpp$")

# libsidplayfp player engine sources (C64 machine emulator, SID tune loader, player).
# 3.x dropped mixer.cpp and the MD5 utils (now header-only hashlib).
set(SIDPLAYFP_SRC "${libsidplayfp_SOURCE_DIR}/src")
set(SIDPLAYFP_SOURCES
    ${SIDPLAYFP_SRC}/EventScheduler.cpp
    ${SIDPLAYFP_SRC}/player.cpp
    ${SIDPLAYFP_SRC}/simpleMixer.cpp
    ${SIDPLAYFP_SRC}/psiddrv.cpp
    ${SIDPLAYFP_SRC}/reloc65.cpp
    ${SIDPLAYFP_SRC}/sidemu.cpp
    ${SIDPLAYFP_SRC}/sidplayfp/sidplayfp.cpp
    ${SIDPLAYFP_SRC}/sidplayfp/SidConfig.cpp
    ${SIDPLAYFP_SRC}/sidplayfp/SidInfo.cpp
    ${SIDPLAYFP_SRC}/sidplayfp/SidTune.cpp
    ${SIDPLAYFP_SRC}/sidplayfp/SidTuneInfo.cpp
    ${SIDPLAYFP_SRC}/sidplayfp/sidbuilder.cpp
    ${SIDPLAYFP_SRC}/builders/residfp-builder/residfp-builder.cpp
    ${SIDPLAYFP_SRC}/builders/residfp-builder/residfp-emu.cpp
    ${SIDPLAYFP_SRC}/c64/c64.cpp
    ${SIDPLAYFP_SRC}/c64/mmu.cpp
    ${SIDPLAYFP_SRC}/c64/CPU/mos6510.cpp
    ${SIDPLAYFP_SRC}/c64/CPU/mos6510debug.cpp
    ${SIDPLAYFP_SRC}/c64/CIA/SerialPort.cpp
    ${SIDPLAYFP_SRC}/c64/CIA/interrupt.cpp
    ${SIDPLAYFP_SRC}/c64/CIA/mos652x.cpp
    ${SIDPLAYFP_SRC}/c64/CIA/timer.cpp
    ${SIDPLAYFP_SRC}/c64/CIA/tod.cpp
    ${SIDPLAYFP_SRC}/c64/VIC_II/mos656x.cpp
    ${SIDPLAYFP_SRC}/sidtune/MUS.cpp
    ${SIDPLAYFP_SRC}/sidtune/PSID.cpp
    ${SIDPLAYFP_SRC}/sidtune/SidTuneBase.cpp
    ${SIDPLAYFP_SRC}/sidtune/SidTuneTools.cpp
    ${SIDPLAYFP_SRC}/sidtune/p00.cpp
    ${SIDPLAYFP_SRC}/sidtune/prg.cpp
)

add_library(breadbin_sid STATIC ${RESIDFP_SOURCES} ${SIDPLAYFP_SOURCES})
if(SID_AVX2)
    target_sources(breadbin_sid PRIVATE src/residfp/SincAVX2.cpp)
    set_source_files_properties(src/residfp/SincAVX2.cpp PROPERTIES COMPILE_OPTIONS /arch:AVX2)
endif()
target_compile_features(breadbin_sid PUBLIC cxx_std_20)
target_include_directories(breadbin_sid
    PUBLIC
        "${SID_GEN_DIR}"
        "${RESIDFP_DIR}"
        "${SIDPLAYFP_SRC}"
    PRIVATE
        src/residfp            # stub autotools config.h for libsidplayfp
        "${SIDPLAYFP_SRC}/builders/residfp-builder"
)
# HAVE_CONFIG_H only for libsidplayfp sources (not JUCE, which has its own pnglib config.h)
set_source_files_properties(${SIDPLAYFP_SOURCES} PROPERTIES COMPILE_DEFINITIONS HAVE_CONFIG_H)
if(MSVC)
    # /Zc:__cplusplus is PUBLIC because siddefs-fp.h (included by SIDEngine.cpp) checks __cplusplus.
    target_compile_options(breadbin_sid PRIVATE /FS /W0 PUBLIC /Zc:__cplusplus)
endif()

# Plugin sources
set(PLUGIN_SOURCES
    src/PluginProcessor.cpp
    src/PluginProcessor.h
    src/PluginEditor.cpp
    src/PluginEditor.h
    src/SIDEngine.cpp
    src/SIDEngine.h
    src/SidFilePlayer.cpp
    src/SidFilePlayer.h
)

# Add binary assets (background image, fonts)
juce_add_binary_data(BreadbinAssets
    SOURCES
        assets/background.jpg
        assets/PressStart2P-Regular.ttf
        assets/Lato-Regular.ttf
        assets/Lato-Bold.ttf
        assets/JetBrainsMono-Regular.ttf
        assets/background_clean.png
        assets/logo.png
        assets/popup_grid.png
)

juce_add_plugin(Breadbin
    COMPANY_NAME "Eric Steenwerth"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    PLUGIN_MANUFACTURER_CODE Estw
    PLUGIN_CODE Bred
    FORMATS VST3 Standalone
    BUNDLE_ID "com.ericsteenwerth.breadbin"
    PRODUCT_NAME "Breadbin"
    DESCRIPTION "C64 Dual SID Synthesizer"
)

target_sources(Breadbin PRIVATE ${PLUGIN_SOURCES})

target_include_directories(Breadbin PRIVATE
    ${GHOSTMOON_TOOLS_INCLUDE_DIR}
    src
)

# ASIO support (Windows standalone). JUCE 9 bundles the required ASIO SDK headers,
# so an external Steinberg SDK installation is no longer necessary.
if(WIN32)
    target_compile_definitions(Breadbin PUBLIC JUCE_ASIO=1)
endif()

target_compile_definitions(Breadbin PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    # Disable plugin host formats that cause compile issues on Windows
    JUCE_PLUGINHOST_LV2=0
    JUCE_PLUGINHOST_AU=0
    # HarfBuzz fix for SDK 26100
    HB_MUTEX_IMPL_STD_MUTEX=1
    # Windows socket fix
    WIN32
)

# MSVC parallel build fix
if(MSVC)
    target_compile_options(Breadbin PRIVATE /FS)
endif()

target_link_libraries(Breadbin
    PRIVATE
        BreadbinAssets
        breadbin_sid
        ghostmoon_oss::dsp
        ghostmoon_oss::core
        ghostmoon_oss::ui_synthwave
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_audio_devices
        juce::juce_gui_basics
        juce::juce_dsp
        melatonin_blur
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)

# --- Test suites ---

# Standalone LFO math tests (no JUCE dependency, fast)
add_executable(BreadbinLFOTests
    tests/LFOTests.cpp
)
target_compile_features(BreadbinLFOTests PRIVATE cxx_std_20)

# Standalone mutation tests (no JUCE dependency, fast)
add_executable(BreadbinMutationTests
    tests/MutationTests.cpp
)
target_compile_features(BreadbinMutationTests PRIVATE cxx_std_20)

# Integration tests (JUCE-linked, full signal path)
add_executable(BreadbinIntegrationTests
    tests/IntegrationTests.cpp
    ${PLUGIN_SOURCES}
)
target_include_directories(BreadbinIntegrationTests PRIVATE
    ${GHOSTMOON_TOOLS_INCLUDE_DIR}
    src
)
target_link_libraries(BreadbinIntegrationTests PRIVATE
    BreadbinAssets
    breadbin_sid
    ghostmoon_oss::dsp
    ghostmoon_oss::core
    ghostmoon_oss::ui_synthwave
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_audio_devices
    juce::juce_gui_basics
    juce::juce_dsp
    melatonin_blur
)
target_compile_definitions(BreadbinIntegrationTests PRIVATE
    BREADBIN_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests"
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_PLUGINHOST_LV2=0
    JUCE_PLUGINHOST_AU=0
    HB_MUTEX_IMPL_STD_MUTEX=1
    WIN32
)
target_compile_features(BreadbinIntegrationTests PRIVATE cxx_std_20)
if(SID_AVX2)
    set_property(SOURCE tests/IntegrationTests.cpp APPEND PROPERTY COMPILE_DEFINITIONS BREADBIN_TEST_AVX2=1)
endif()
if(MSVC)
    target_compile_options(BreadbinIntegrationTests PRIVATE /FS)
endif()

enable_testing()
add_test(NAME LFOTests COMMAND BreadbinLFOTests)
add_test(NAME MutationTests COMMAND BreadbinMutationTests)
add_test(NAME IntegrationTests COMMAND BreadbinIntegrationTests)

