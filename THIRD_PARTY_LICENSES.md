# Third-party licence record

Breadbin is distributed under `AGPL-3.0-only`. This record identifies the
third-party software combined with the project and the attribution material
that must accompany source and binary distributions.

| Dependency | Upstream and revision | Licence | Reuse mode | Files inspected |
|---|---|---|---|---|
| JUCE | [`juce-framework/JUCE`](https://github.com/juce-framework/JUCE) [`9.0.6` / `654bdbc7a9db0dae90849b44abe91f339e9f0768`](https://github.com/juce-framework/JUCE/tree/654bdbc7a9db0dae90849b44abe91f339e9f0768) | `AGPL-3.0-only` (the option selected by Breadbin) | Dependency, via CPM | `LICENSE.md`, `CMakeLists.txt`, `BREAKING_CHANGES.md`, and JUCE's ASIO module headers |
| libsidplayfp | [`libsidplayfp/libsidplayfp`](https://github.com/libsidplayfp/libsidplayfp) [`v3.1.2` / `b1e8f1deedf41d343123319237c0d008d72cbea7`](https://github.com/libsidplayfp/libsidplayfp/tree/b1e8f1deedf41d343123319237c0d008d72cbea7) (tarball SHA-256 `6d16c20e523ac4d3e385531dafe247a830b59bcb4eb73a557f15cf4e7ae6da84`) | `GPL-2.0-or-later`; Breadbin uses the GPLv3-or-later option | Directly compiled source, via the release tarball | `COPYING`, `NEWS.md`, `src/player.cpp`, `src/sidplayfp/sidplayfp.h`, `src/builders/residfp-builder/residfp.h`, and the CMake source list |
| libresidfp (reSIDfp) | [`libsidplayfp/libresidfp`](https://github.com/libsidplayfp/libresidfp) [`v1.3.0` / `5393471a02a505ff43aa710148b2d35289b72c31`](https://github.com/libsidplayfp/libresidfp/tree/5393471a02a505ff43aa710148b2d35289b72c31) (tarball SHA-256 `6de8880dcfc11b993107f71b538262f08ae07fd0e595297ce776f641b5435b38`) | `GPL-2.0-or-later`; Breadbin uses the GPLv3-or-later option | Directly compiled source, via the release tarball | `COPYING`, `NEWS.md`, `src/SID.h`, `src/SID.cpp`, `src/Filter.h`, `src/Noise.h`, `src/residfp/residfp_defs.h` |
| melatonin_blur | [`sudara/melatonin_blur`](https://github.com/sudara/melatonin_blur) [`main` / `fcc18578d9db3f9400c74ee1bb2eb1070ee959f9`](https://github.com/sudara/melatonin_blur/tree/fcc18578d9db3f9400c74ee1bb2eb1070ee959f9) | `MIT` | Dependency, via FetchContent | `LICENSE` and the CMake integration |
| ghostmoon-oss | [`Project12x/ghostmoongpl`](https://github.com/Project12x/ghostmoongpl) [`4a214505bdf31d6de25c3533d524973846da3c1a`](https://github.com/Project12x/ghostmoongpl/tree/4a214505bdf31d6de25c3533d524973846da3c1a) (overridable with `GHOSTMOON_OSS_DIR`) | `LGPL-2.1-or-later` (`dsp`), `MIT` (`core`, `ui_synthwave`) | Dependency, via CPM (or `add_subdirectory` for a local override) | `README.md`, `dsp/include/ghostmoon/ReverbSC.h`, and the CMake target use |

## Local changes to libresidfp (2026-12-23)

The upstream check on 2026-12-23 found HEAD `17c9c06b674398b695a1b3afbeaf1ff1eae73949`.
Keep the v1.3.0 pin above to preserve the approved sound. The corresponding
source includes `cmake/SidFilter.cmake` and `src/residfp/SincAVX2.cpp`.
The former adapts a build-local copy of SID.h, Filter.h, the 6581 and 8580
filter and integrator headers and resample/SincResampler.cpp. It preserves
notices and marks the changes. The latter implements the integer dot product
for the existing resampler. Also inspected SID.cpp and FilterModelConfig.h.
No new runtime dependency.

## Distribution requirements

- Provide the complete corresponding source for the exact Breadbin release,
  including build scripts and all local modifications to the dependencies.
- Include the GNU AGPLv3 text, libsidplayfp's and libresidfp's GPL notices, and the MIT/LGPL
  notices and licence texts required by the dependencies in every source and
  binary distribution.
- Do not use the JUCE commercial EULA for this combined work. Breadbin selects
  JUCE's AGPLv3 option so that its terms are compatible with the directly
  compiled GPL-2.0-or-later SID engine.
