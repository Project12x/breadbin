cmake_minimum_required(VERSION 3.22)
project(Breadbin VERSION 1.0.0 LANGUAGES C CXX)

if(APPLE)
    if("$ENV{HOME}" STREQUAL "")
        message(FATAL_ERROR
            "HOME is required to configure the user-local macOS plugin install root")
    endif()
    file(REAL_PATH "$ENV{HOME}" BREADBIN_CONFIGURED_HOME)
    set(BREADBIN_CONFIGURED_USER_PLUGIN_ROOT
        "${BREADBIN_CONFIGURED_HOME}/Library/Audio/Plug-Ins")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# CPM for dependency management
set(CPM_DOWNLOAD_VERSION 0.38.1)
if(NOT EXISTS "${CMAKE_BINARY_DIR}/cmake/CPM.cmake")
    file(DOWNLOAD
        "https://github.com/cpm-cmake/CPM.cmake/releases/download/v${CPM_DOWNLOAD_VERSION}/CPM.cmake"
        "${CMAKE_BINARY_DIR}/cmake/CPM.cmake"
    )
endif()
include(${CMAKE_BINARY_DIR}/cmake/CPM.cmake)

# JUCE 9.0.0, pinned to the annotated release commit.
# Upstream: https://github.com/juce-framework/JUCE @ f8f8864172464b9adf9eba6101e1f784838d1597
# Reuse mode: dependency. Breadbin selects JUCE's AGPLv3 option because the project
# directly compiles GPL-2.0-or-later libsidplayfp/reSIDfp; the combined work is AGPL-3.0-only.
# JUCE 9's CMake integration and breaking-change notes were reviewed.
CPMAddPackage(
    NAME JUCE
    GIT_TAG f8f8864172464b9adf9eba6101e1f784838d1597
    GITHUB_REPOSITORY juce-framework/JUCE
    OPTIONS
        "JUCE_BUILD_EXTRAS OFF"
        "JUCE_BUILD_EXAMPLES OFF"
)

# melatonin_blur (frosted-glass blur, MIT). JUCE module — fetch into a folder literally named
# "melatonin_blur" so juce_add_module finds melatonin_blur.h (CPM's "-src" suffix breaks that).
include(FetchContent)
FetchContent_Declare(melatonin_blur
    GIT_REPOSITORY https://github.com/sudara/melatonin_blur.git
    GIT_TAG v1.4
    SOURCE_DIR "${CMAKE_BINARY_DIR}/melatonin_blur")
FetchContent_MakeAvailable(melatonin_blur)

# libsidplayfp (for reSIDfp + full player engine)
# Use release tarball (not git) because it includes pre-built .bin files
# (psiddrv.bin, sidplayer1.bin, sidplayer2.bin) generated from 6502 assembly
CPMAddPackage(
    NAME libsidplayfp
    VERSION 2.16.0
    URL https://github.com/libsidplayfp/libsidplayfp/releases/download/v2.16.0/libsidplayfp-2.16.0.tar.gz
    DOWNLOAD_ONLY YES
)

get_filename_component(BREADBIN_DEFAULT_GHOSTMOON_OSS_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../ghostmoongpl" ABSOLUTE)
set(GHOSTMOON_OSS_DIR "${BREADBIN_DEFAULT_GHOSTMOON_OSS_DIR}"
    CACHE PATH "Path to the ghostmoon-oss repo")
if(NOT EXISTS "${GHOSTMOON_OSS_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "GHOSTMOON_OSS_DIR must contain ghostmoon-oss CMakeLists.txt: ${GHOSTMOON_OSS_DIR}")
endif()
add_subdirectory("${GHOSTMOON_OSS_DIR}" "${CMAKE_BINARY_DIR}/ghostmoon_oss-build")

get_filename_component(BREADBIN_DEFAULT_GHOSTMOON_TOOLS_INCLUDE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../ghostmoon/tools/include" ABSOLUTE)
set(GHOSTMOON_TOOLS_INCLUDE_DIR
    "${BREADBIN_DEFAULT_GHOSTMOON_TOOLS_INCLUDE_DIR}"
    CACHE PATH "Path to ghostmoon profiling/test tool headers")
if(NOT EXISTS
   "${GHOSTMOON_TOOLS_INCLUDE_DIR}/ghostmoon_tools/CpuProfileHarness.h")
    message(FATAL_ERROR
        "GHOSTMOON_TOOLS_INCLUDE_DIR must contain ghostmoon_tools/CpuProfileHarness.h: ${GHOSTMOON_TOOLS_INCLUDE_DIR}")
endif()

# Collect reSIDfp source files
set(RESIDFP_DIR "${libsidplayfp_SOURCE_DIR}/src/builders/residfp-builder/residfp")
file(GLOB RESIDFP_SOURCES
    "${RESIDFP_DIR}/*.cpp"
    "${RESIDFP_DIR}/*.h"
    "${RESIDFP_DIR}/resample/*.cpp"
    "${RESIDFP_DIR}/resample/*.h"
)
# Exclude test file (uses deprecated std::auto_ptr)
list(FILTER RESIDFP_SOURCES EXCLUDE REGEX "test\\.cpp$")

# libsidplayfp player engine sources (C64 machine emulator, SID tune loader, player)
set(SIDPLAYFP_SRC "${libsidplayfp_SOURCE_DIR}/src")
set(SIDPLAYFP_SOURCES
    # Core engine
    ${SIDPLAYFP_SRC}/EventScheduler.cpp
    ${SIDPLAYFP_SRC}/player.cpp
    ${SIDPLAYFP_SRC}/mixer.cpp
    ${SIDPLAYFP_SRC}/simpleMixer.cpp
    ${SIDPLAYFP_SRC}/psiddrv.cpp
    ${SIDPLAYFP_SRC}/reloc65.cpp
    ${SIDPLAYFP_SRC}/sidemu.cpp
    # Public API
    ${SIDPLAYFP_SRC}/sidplayfp/sidplayfp.cpp
    ${SIDPLAYFP_SRC}/sidplayfp/SidConfig.cpp
    ${SIDPLAYFP_SRC}/sidplayfp/SidInfo.cpp
    ${SIDPLAYFP_SRC}/sidplayfp/SidTune.cpp
    ${SIDPLAYFP_SRC}/sidplayfp/SidTuneInfo.cpp
    ${SIDPLAYFP_SRC}/sidplayfp/sidbuilder.cpp
    # Builder bridge (reSIDfp)
    ${SIDPLAYFP_SRC}/builders/residfp-builder/residfp-builder.cpp
    ${SIDPLAYFP_SRC}/builders/residfp-builder/residfp-emu.cpp
    # C64 machine
    ${SIDPLAYFP_SRC}/c64/c64.cpp
    ${SIDPLAYFP_SRC}/c64/mmu.cpp
    # CPU (6502)
    ${SIDPLAYFP_SRC}/c64/CPU/mos6510.cpp
    ${SIDPLAYFP_SRC}/c64/CPU/mos6510debug.cpp
    # CIA
    ${SIDPLAYFP_SRC}/c64/CIA/SerialPort.cpp
    ${SIDPLAYFP_SRC}/c64/CIA/interrupt.cpp
    ${SIDPLAYFP_SRC}/c64/CIA/mos652x.cpp
    ${SIDPLAYFP_SRC}/c64/CIA/timer.cpp
    ${SIDPLAYFP_SRC}/c64/CIA/tod.cpp
    # VIC-II
    ${SIDPLAYFP_SRC}/c64/VIC_II/mos656x.cpp
    # Tune loaders
    ${SIDPLAYFP_SRC}/sidtune/MUS.cpp
    ${SIDPLAYFP_SRC}/sidtune/PSID.cpp
    ${SIDPLAYFP_SRC}/sidtune/SidTuneBase.cpp
    ${SIDPLAYFP_SRC}/sidtune/SidTuneTools.cpp
    ${SIDPLAYFP_SRC}/sidtune/p00.cpp
    ${SIDPLAYFP_SRC}/sidtune/prg.cpp
    # Utils
    ${SIDPLAYFP_SRC}/utils/MD5/MD5.cpp
    ${SIDPLAYFP_SRC}/utils/md5Factory.cpp
)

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
    src/residfp/version.cc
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

set(BREADBIN_FORMATS VST3 Standalone)
if(APPLE)
    list(APPEND BREADBIN_FORMATS AU)
endif()

juce_add_plugin(Breadbin
    COMPANY_NAME "Eric Steenwerth"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    PLUGIN_MANUFACTURER_CODE Estw
    PLUGIN_CODE Bred
    FORMATS ${BREADBIN_FORMATS}
    BUNDLE_ID "com.ericsteenwerth.breadbin"
    PRODUCT_NAME "Breadbin"
    DESCRIPTION "C64 Dual SID Synthesizer"
)

target_sources(Breadbin PRIVATE
    ${PLUGIN_SOURCES}
    ${RESIDFP_SOURCES}
    ${SIDPLAYFP_SOURCES}
)

target_include_directories(Breadbin PRIVATE
    # Local config headers (must come FIRST to override missing .in templates)
    src/residfp
    ${libsidplayfp_SOURCE_DIR}/src
    ${libsidplayfp_SOURCE_DIR}/src/builders/residfp-builder
    ${RESIDFP_DIR}
    ${RESIDFP_DIR}/resample
    ${GHOSTMOON_TOOLS_INCLUDE_DIR}
    src
)

target_compile_definitions(Breadbin PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    # Disable plugin host formats that cause compile issues on Windows
    JUCE_PLUGINHOST_LV2=0
    JUCE_PLUGINHOST_AU=0
    # HarfBuzz fix for SDK 26100
    HB_MUTEX_IMPL_STD_MUTEX=1
)

if(WIN32)
    target_compile_definitions(Breadbin PUBLIC
        JUCE_ASIO=1
        WIN32
    )
endif()

# HAVE_CONFIG_H only for libsidplayfp sources (not JUCE, which has its own pnglib config.h)
set_source_files_properties(${SIDPLAYFP_SOURCES}
    PROPERTIES COMPILE_DEFINITIONS HAVE_CONFIG_H
)

# MSVC parallel build fix
if(MSVC)
    target_compile_options(Breadbin PRIVATE /FS)
endif()

target_link_libraries(Breadbin
    PRIVATE
        BreadbinAssets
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
    ${RESIDFP_SOURCES}
    ${SIDPLAYFP_SOURCES}
)
target_include_directories(BreadbinIntegrationTests PRIVATE
    src/residfp
    ${libsidplayfp_SOURCE_DIR}/src
    ${libsidplayfp_SOURCE_DIR}/src/builders/residfp-builder
    ${RESIDFP_DIR}
    ${RESIDFP_DIR}/resample
    src
)
target_link_libraries(BreadbinIntegrationTests PRIVATE
    BreadbinAssets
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
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_PLUGINHOST_LV2=0
    JUCE_PLUGINHOST_AU=0
    HB_MUTEX_IMPL_STD_MUTEX=1
)
if(WIN32)
    target_compile_definitions(BreadbinIntegrationTests PRIVATE WIN32)
endif()
target_compile_features(BreadbinIntegrationTests PRIVATE cxx_std_20)
# HAVE_CONFIG_H scoped to sidplayfp sources only (already set via set_source_files_properties above)
if(MSVC)
    target_compile_options(BreadbinIntegrationTests PRIVATE /FS)
endif()

enable_testing()
add_test(NAME LFOTests COMMAND BreadbinLFOTests)
add_test(NAME MutationTests COMMAND BreadbinMutationTests)
add_test(NAME IntegrationTests COMMAND BreadbinIntegrationTests)

if(APPLE)
    string(REPLACE ";" "," BREADBIN_EXPECTED_ARCHS_CSV
        "${CMAKE_OSX_ARCHITECTURES}")

    function(breadbin_add_macos_bundle_validation validation_target bundle_target)
        add_custom_target(${validation_target}
        COMMAND ${CMAKE_COMMAND}
            -DBUNDLE_PATH=$<TARGET_BUNDLE_DIR:${bundle_target}>
            -DBINARY_PATH=$<TARGET_FILE:${bundle_target}>
            -DEXPECTED_ARCHS=${BREADBIN_EXPECTED_ARCHS_CSV}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/ValidateMacOSBundle.cmake
            DEPENDS ${bundle_target}
        VERBATIM
        )
    endfunction()

    breadbin_add_macos_bundle_validation(
        Breadbin_MacValidateStandalone Breadbin_Standalone)
    breadbin_add_macos_bundle_validation(
        Breadbin_MacValidateVST3 Breadbin_VST3)
    breadbin_add_macos_bundle_validation(
        Breadbin_MacValidateAU Breadbin_AU)
    add_custom_target(Breadbin_MacValidateAll
        DEPENDS
            Breadbin_MacValidateStandalone
            Breadbin_MacValidateVST3
            Breadbin_MacValidateAU)

    add_test(NAME MacBundleRejectsUnexpectedArchitecture
        COMMAND ${CMAKE_COMMAND}
            -DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/MacBundleUnexpectedArchTest
            -DVALIDATOR_PATH=${CMAKE_CURRENT_SOURCE_DIR}/cmake/ValidateMacOSBundle.cmake
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/ValidateMacOSBundleUnexpectedArchitecture.cmake
    )

    foreach(install_test_case
            RejectsSystemAndEscapedRoots
            StagedCopyFailurePreservesInstalledBundles
            SecondSwapFailureRollsBackInstalledBundles
            AuBackupFailureRollsBackInstalledBundles
            SnapshotCollisionDoesNotMerge
            SnapshotTokenFalseyValues
            RejectsUnsafeReleaseRoots
            SnapshotCollisionRetriesWithSequence
            FirstTimeHomeRootCreatesAncestors
            ConcurrentInstallsKeepPluginPairConsistent
            TransactionLockTimeoutPreservesInstalledBundles
            InstallsIntoAllowedTemporaryRoot)
        add_test(NAME MacOSInstall${install_test_case}
            COMMAND ${CMAKE_COMMAND}
                -DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/MacOSInstall${install_test_case}Test
                -DINSTALLER_PATH=${CMAKE_CURRENT_SOURCE_DIR}/cmake/InstallMacOSBundles.cmake
                -DCASE=${install_test_case}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/InstallMacOSBundles.cmake
        )
    endforeach()
    add_test(NAME MacOSConfigurationRejectsEmptyHome
        COMMAND ${CMAKE_COMMAND}
            -DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/MacOSConfigurationRejectsEmptyHomeTest
            -DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/ConfigureMacOSWithoutHome.cmake
    )

    install(CODE "
        set(BREADBIN_STANDALONE_BUNDLE
            \"$<TARGET_BUNDLE_DIR:Breadbin_Standalone>\")
        set(BREADBIN_VST3_BUNDLE
            \"$<TARGET_BUNDLE_DIR:Breadbin_VST3>\")
        set(BREADBIN_AU_BUNDLE
            \"$<TARGET_BUNDLE_DIR:Breadbin_AU>\")
        set(BREADBIN_RELEASES_DIR \"${CMAKE_CURRENT_SOURCE_DIR}/releases\")
        set(BREADBIN_EXPECTED_RELEASES_DIR
            \"${CMAKE_CURRENT_SOURCE_DIR}/releases\")
        set(BREADBIN_USER_PLUGIN_ROOT
            \"${BREADBIN_CONFIGURED_USER_PLUGIN_ROOT}\")
        set(BREADBIN_EXPECTED_USER_PLUGIN_ROOT
            \"${BREADBIN_CONFIGURED_USER_PLUGIN_ROOT}\")
        include(\"${CMAKE_CURRENT_SOURCE_DIR}/cmake/InstallMacOSBundles.cmake\")
    " COMPONENT BreadbinMacLocal)
endif()
