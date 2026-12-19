cmake_minimum_required(VERSION 3.22)

project(GRAB VERSION 1.0.0 LANGUAGES C CXX)  # bump with each release; tag vX.Y.Z to match

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# This machine has a global vcpkg MSBuild integration that injects an
# "applocal" post-build step invoking pwsh.exe (PowerShell Core, not installed
# here), which errors on every target. We don't use vcpkg; disable its
# integration for OUR generated project only. Nothing system-wide is changed.
if(CMAKE_GENERATOR MATCHES "Visual Studio")
    set(CMAKE_VS_GLOBALS "VcpkgEnabled=false")
endif()

# ---------------------------------------------------------------------------
# JUCE 8 (fetched and pinned; never installed system-wide, never committed)
# ---------------------------------------------------------------------------
include(FetchContent)

set(JUCE_TAG "8.0.15" CACHE STRING "JUCE git tag to build against")

FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        ${JUCE_TAG}
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(JUCE)

# ---------------------------------------------------------------------------
# roli_blocks_basics  (vendored copy, patched for JUCE 8 — see PATCHES.md)
# ---------------------------------------------------------------------------
juce_add_module("${CMAKE_CURRENT_SOURCE_DIR}/third_party/roli_blocks_basics")

# ---------------------------------------------------------------------------
# Portable SysEx decoder helpers (no JUCE; also parses offline hex dumps)
# ---------------------------------------------------------------------------
add_subdirectory(libs/sea_sysex)

# ---------------------------------------------------------------------------
# seadecode: portable offline decoder CLI (no JUCE). Parses hex dumps and
# USB-MIDI captures (Wireshark/USBPcap) into decoded ROLI messages.
# ---------------------------------------------------------------------------
add_executable(seadecode src/seadecode/Main.cpp)
target_link_libraries(seadecode PRIVATE sea_sysex)
target_compile_features(seadecode PRIVATE cxx_std_17)

# ---------------------------------------------------------------------------
# Phase 1 target: seaprobe
#   Minimal console app. Its sole Phase-1 job is to force the whole
#   roli_blocks_basics module to compile and link against JUCE 8.
#   It opens no MIDI port and performs no device I/O in Phase 1.
# ---------------------------------------------------------------------------
juce_add_console_app(seaprobe
    PRODUCT_NAME "seaprobe")

target_sources(seaprobe PRIVATE
    src/seaprobe/Main.cpp)

target_include_directories(seaprobe PRIVATE src/common)

target_compile_definitions(seaprobe PRIVATE
    JUCE_STANDALONE_APPLICATION=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_MODAL_LOOPS_PERMITTED=1
    DONT_SET_USING_JUCE_NAMESPACE=1
    # Make roli_blocks_basics log its handshake / keepalive / topology events
    # (e.g. "API Try <uid>" when beginAPIMode is sent) to stderr.
    LOG_BLOCKS_CONNECTIVITY=1)

target_link_libraries(seaprobe PRIVATE
    sea_sysex
    roli_blocks_basics
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------
# Phase 4 target: GRAB (minimal JUCE GUI)
#   One control per device-reported config item; Save to device; JSON presets.
# ---------------------------------------------------------------------------
juce_add_gui_app(GRAB
    PRODUCT_NAME "GRAB"
    # App icon (taskbar/dock/window + embedded exe icon + mac .app .icns). JUCE builds
    # the per-platform icons from these PNGs. Source + regen: installer/make-icons.py.
    ICON_BIG   "${CMAKE_CURRENT_SOURCE_DIR}/installer/GRAB-1024.png"
    ICON_SMALL "${CMAKE_CURRENT_SOURCE_DIR}/installer/GRAB.png")

target_sources(GRAB PRIVATE
    src/gui/Main.cpp
    src/gui/MainComponent.cpp
    src/gui/Rise2Component.cpp
    src/gui/AppPreview.cpp)

# Native title bar theming (src/gui/TitleBar.h): Cocoa on macOS, DWM on Windows, no-op on Linux.
if(APPLE)
    target_sources(GRAB PRIVATE src/gui/TitleBar.mm)
else()
    target_sources(GRAB PRIVATE src/gui/TitleBar.cpp)
endif()

target_include_directories(GRAB PRIVATE src/common src/gui)

target_compile_definitions(GRAB PRIVATE
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_MODAL_LOOPS_PERMITTED=0
    DONT_SET_USING_JUCE_NAMESPACE=1
    LOG_BLOCKS_CONNECTIVITY=1
    # MIDI backend on Windows: plain WinMM (JUCE default). Issue #7 / Microsoft's Pete Brown:
    # WinRT MIDI 1.0 is NOT multi-client without Windows MIDI Services (same limit as WinMM), and its
    # BLE endpoints don't work with most ROLI devices - so it's the wrong choice here. Multi-client
    # comes from Windows MIDI Services (Win 11 25H2+, default API mode), which reroutes WinMM itself
    # and makes it multi-client with no app change. So we stay on WinMM and let WMS do the sharing.
    GRAB_VERSION="${PROJECT_VERSION}")

# Treat source as UTF-8 and emit UTF-8 narrow literals (MSVC otherwise uses the system
# codepage, mangling any non-ASCII text). Pair with grab::u8()/String::fromUTF8 to decode.
if(MSVC)
    target_compile_options(GRAB PRIVATE /utf-8)
endif()

# ---------------------------------------------------------------------------
# Localisation: embed the UI translation files (JUCE LocalisedStrings format)
# so they ship inside the binary. Add languages in localization/ and list them
# here; Main.cpp picks one by the system language. See localization/README.md.
# ---------------------------------------------------------------------------
juce_add_binary_data(GRABTranslations SOURCES
    localization/grab_fr.txt
    localization/grab_it.txt
    localization/grab_de.txt
    localization/grab_es.txt)

# ---------------------------------------------------------------------------
# Device art V2: embed the designer's device-art SVGs (design/device-art) so
# KeyboardView can draw them via juce::Drawable instead of the hand-drawn vector
# art. Phase 1 = Control blocks only; more families are added here as they are
# wired in. A distinct namespace/header keeps it from colliding with
# GRABTranslations' default BinaryData namespace.
# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
# UI font: Red Hat Display (SIL OFL 1.1, fonts/OFL.txt). The redesign's type
# family; three static weights are embedded and wired in GrabLookAndFeel. A
# distinct namespace keeps it off the default BinaryData namespace.
# ---------------------------------------------------------------------------
juce_add_binary_data(GRABFonts
    NAMESPACE FontData
    HEADER_NAME GRABFonts.h
    SOURCES
        fonts/RedHatDisplayRegular.ttf
        fonts/RedHatDisplayMedium.ttf
        fonts/RedHatDisplaySemiBold.ttf)

juce_add_binary_data(GRABDeviceArt
    NAMESPACE DeviceArtData
    HEADER_NAME DeviceArtData.h
    SOURCES
        design/device-art/art-v2/models/control-live.svg
        design/device-art/art-v2/models/control-loop.svg
        design/device-art/art-v2/models/control-touch.svg
        design/device-art/art-v2/models/control-developer.svg
        design/device-art/art-v2/models/seaboard-block-24.svg
        design/device-art/art-v2/models/lightpad-block.svg
        design/device-art/art-v2/models/grand-studio-37.svg
        design/device-art/art-v2/models/grand-stage-61.svg
        design/device-art/art-v2/models/grand-88.svg
        design/device-art/art-v2/models/lumi-24.svg
        design/device-art/art-v2/models/piano-49.svg
        design/device-art/art-v2/models/rise-25.svg
        design/device-art/art-v2/models/rise-49.svg)

target_link_libraries(GRAB PRIVATE
    sea_sysex
    roli_blocks_basics
    GRABTranslations
    GRABDeviceArt
    GRABFonts
    juce::juce_gui_extra
    juce::juce_audio_devices
    juce::juce_cryptography
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------
# Windows installer (NSIS). Builds a single GRAB-<version>-Windows-Setup.exe that
# installs GRAB + the two CLI helpers into Program Files with shortcuts and an
# uninstaller. Unsigned for v1.0 (Authenticode signing wired later). The release
# workflow builds this; locally, configure then `cmake --build build --target
# package-windows` (needs NSIS/makensis on PATH or in Program Files).
# ---------------------------------------------------------------------------
if(WIN32)
    find_program(MAKENSIS_EXE makensis
        HINTS "$ENV{PROGRAMFILES\(x86\)}/NSIS"
              "C:/Program Files (x86)/NSIS"
              "C:/Program Files/NSIS")

    set(NSIS_STAGE_DIR  "${CMAKE_BINARY_DIR}/installer/stage")
    set(NSIS_OUTPUT_DIR "${CMAKE_BINARY_DIR}/installer")

    # NSIS's File/OutFile directives reject forward-slash paths ("no files found"),
    # so the template gets native (backslash) copies of every path.
    file(TO_NATIVE_PATH "${NSIS_STAGE_DIR}"           NSIS_STAGE_DIR_WIN)
    file(TO_NATIVE_PATH "${NSIS_OUTPUT_DIR}"          NSIS_OUTPUT_DIR_WIN)
    file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}/LICENSE" GRAB_NSIS_LICENSE_WIN)

    # Optional branding: emit the icon !defines only when the asset is present,
    # so the installer builds today (NSIS default icon) and gains branding later
    # by dropping installer/GRAB.ico into the repo - no template change needed.
    if(EXISTS "${CMAKE_SOURCE_DIR}/installer/GRAB.ico")
        file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}/installer/GRAB.ico" GRAB_NSIS_ICON_WIN)
        set(GRAB_NSIS_ICON_BLOCK
            "!define MUI_ICON \"${GRAB_NSIS_ICON_WIN}\"\n!define MUI_UNICON \"${GRAB_NSIS_ICON_WIN}\"")
    else()
        set(GRAB_NSIS_ICON_BLOCK "; (no installer/GRAB.ico present - using the NSIS default icon)")
    endif()

    configure_file("${CMAKE_SOURCE_DIR}/installer/grab.nsi.in"
                   "${CMAKE_BINARY_DIR}/installer/grab.nsi" @ONLY)

    if(MAKENSIS_EXE)
        add_custom_target(package-windows
            COMMAND ${CMAKE_COMMAND} -E make_directory "${NSIS_STAGE_DIR}"
            COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:GRAB>"      "${NSIS_STAGE_DIR}/GRAB.exe"
            COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:seaprobe>"  "${NSIS_STAGE_DIR}/seaprobe.exe"
            COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:seadecode>" "${NSIS_STAGE_DIR}/seadecode.exe"
            COMMAND "${MAKENSIS_EXE}" "${CMAKE_BINARY_DIR}/installer/grab.nsi"
            DEPENDS GRAB seaprobe seadecode
            VERBATIM
            COMMENT "Building GRAB Windows installer (NSIS)")
    else()
        message(STATUS "NSIS (makensis) not found - the 'package-windows' target is unavailable. Install NSIS to build the Windows installer.")
    endif()
endif()
