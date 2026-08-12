# How To Guide

## Building

### Windows

#### Prerequisites

- Visual Studio 2022 with C++ workload
- CMake 3.22+
- JUCE 9.0.0 and libsidplayfp 2.16.0 (fetched automatically via CPM)
- No external ASIO SDK is required; JUCE 9 bundles the required ASIO headers for Windows standalone support

#### Build and test

```powershell
# Configure
cmake -B build -G "Visual Studio 17 2022"

# Build Release
cmake --build build --config Release

# Build Release (clean — required when you see MSB8028 or stale-artifact symptoms;
# shared intermediate dirs between JUCE module targets can corrupt incremental links)
cmake --build build --config Release --target Breadbin_All --clean-first

# Build Debug
cmake --build build --config Debug
```

#### Test

```powershell
ctest --test-dir build -C Release
```

#### Output and installation

- **Standalone**: `build/Breadbin_artefacts/Release/Standalone/Breadbin.exe`
- **VST3**: `build/Breadbin_artefacts/Release/VST3/Breadbin.vst3/`

Run `Breadbin.exe` directly, or copy `Breadbin.vst3` to
`C:\Program Files\Common Files\VST3\`.

### macOS arm64

#### Prerequisites

- Apple Silicon Mac with Apple Command Line Tools (`xcode-select -p`)
- CMake 3.22 or newer; Stage 1 was verified with official CMake 4.4.1 and Apple clang 21
- JUCE 9.0.0 and libsidplayfp 2.16.0 (fetched automatically via CPM)
- `ghostmoongpl` and `ghostmoon/tools/include` in the sibling layout expected by CMake, or their CMake cache paths set explicitly

#### Standalone-first build

```bash
cmake --preset macos-arm64
cmake --build --preset macos-arm64-standalone --parallel
cmake --build build/macos-arm64 --target Breadbin_MacValidateStandalone --parallel

# After checking the Standalone, build and validate every format.
cmake --build --preset macos-arm64-all --parallel
cmake --build build/macos-arm64 --target Breadbin_MacValidateAll --parallel
```

#### Automated tests

```bash
ctest --test-dir build/macos-arm64 -R '^(LFOTests|IntegrationTests)$' --output-on-failure
build/macos-arm64/BreadbinMutationTests
ctest --test-dir build/macos-arm64 -R '^MacBundleRejectsUnexpectedArchitecture$' --output-on-failure
ctest --test-dir build/macos-arm64 -R '^MacOSInstall|^MacOSConfigurationRejectsEmptyHome$' --output-on-failure
```

`BreadbinMutationTests` intentionally exits `1` at the accepted baseline: 17 of
18 mutations killed, with the triangle-boundary survivor (5.6%). Judge that
command by its reported counts; it is not a passing CTest result.

The integration suite includes the regression that prepares and renders real
SID engines at 96 and 192 kHz. This guards the high-sample-rate path exercised
by Audio Unit hosts as well as the normal signal-path coverage.

#### Output locations

- **Standalone**: `build/macos-arm64/Breadbin_artefacts/Release/Standalone/Breadbin.app`
- **VST3**: `build/macos-arm64/Breadbin_artefacts/Release/VST3/Breadbin.vst3`
- **Audio Unit**: `build/macos-arm64/Breadbin_artefacts/Release/AU/Breadbin.component`

#### Explicit local installation and AU validation

```bash
cmake --install build/macos-arm64 --component BreadbinMacLocal
/usr/bin/auval -v aumu Bred Estw
```

Installation first preserves all three bundles in
`releases/<YYYY-MM-DD_HHMMSS>-<24hex>_macos-arm64/`, then transactionally
replaces only `~/Library/Audio/Plug-Ins/VST3/Breadbin.vst3` and
`~/Library/Audio/Plug-Ins/Components/Breadbin.component`. It does not install
the Standalone into `/Applications`. If `auval` or a host sees stale AU
registration after replacement, quit audio hosts, run
`killall AudioComponentRegistrar`, then rerun `auval` and the host's plug-in
rescan. A normal registrar rediscovery/restart was required in Stage 1.
Successful Stage 1 validation included `auval` render tests from 11.025 through
192 kHz, including 96 and 192 kHz.

#### Host rescans

- **REAPER**: rescan plug-ins, load Breadbin VST3 and AU on separate instrument
  tracks, send MIDI, save and close the project, then reopen it and confirm state
  restoration.
- **FL Studio**: run Plugin Manager's rescan, load Breadbin VST3, send MIDI,
  save and close the project, then reopen it and confirm state restoration.

These host checks remain pending manual confirmation. The Universal preset is
configured but unverified; signing, notarization, and installer work belong to
Stage 2.

## Usage

### Dual SID Modes
- **Stereo Split**: Left SID -> left channel, right SID -> right channel (per-SID pan adjustable).
- **Unison**: Both SIDs play together with detune for thickness.

(A Multitimbral engine mode exists internally but is hidden from the UI — per-voice settings cover the same ground.)

### Voice Modes
- **Mono**: Single note, last-note priority (C64-authentic; pairs with glide).
- **Paraphonic**: Up to 6 notes across the two SID engines, sharing one filter/ADSR.
- **Polyphonic**: Each note gets its own SID pair (independent filter/ADSR), up to the max-notes limit.
- **Poly+Para**: Paraphonic stacking within each polyphonic voice (up to 24 notes).

### Chip Models
8 variants per SID, selectable independently:
- **6581 family** (warmer, grittier filter): MOS 6581, 6581 R2 (bright), 6581 R3 (most common), 6581 R4 (strong combined waveforms).
- **8580 family** (cleaner, tighter bass): MOS 8580, 8580 R5 (darker), CSG 9580 (bright final run), 8580D (digiboost, mellow).

Defaults: left SID = MOS 6581, right SID = MOS 8580.

### Filter Modes
- **LP**: Low-pass (most common SID sound)
- **BP**: Band-pass (nasal, vocal quality)
- **HP**: High-pass (thin, cutting)

### UI Scale
Use the scale selector (top row, 75–150%) to rescale the whole window for high- or low-DPI displays. The choice is saved per machine.

## Presets

- **77 global presets** in the Preset dropdown, grouped into submenus (Leads, Bass, Pads & Keys, Arps & Sequences, FX & Modulation, Classic C64), with curated favorites at the top level.
- **37 voice presets** (Leads, Bass, Pads & Keys, Percussion, FX & Utility).
- Save custom presets via the **Save** button (to file, or into the User Presets menu). User presets live in `%APPDATA%/GPLAudio/Breadbin/Presets/` on Windows and `~/Library/GPLAudio/Breadbin/Presets/` on macOS (JUCE's macOS `userApplicationDataDirectory`).
- Right-click any control for **MIDI Learn / Unlearn**.
