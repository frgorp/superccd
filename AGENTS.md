# Maintainer & Agent Context (`superccd`)

## Project Scope & Design Principles
- **Target cameras:** Exclusively **Fujifilm FinePix S3 Pro and S5 Pro** dual-shot SuperCCD SR `.RAF` files (validated in `SuperCCDEngine.cpp` via `raw_count >= 2 && fuji_width > 0`; unsupported single-shot RAFs such as X-Trans / X-T3 return a clear error).
- **UI toolkit:** **FLTK 1.4.2** (static build) — **zero Qt dependencies**. Keep the UI minimal, fast, dark-themed, and self-contained.
- **Distribution goal:** Single-file, statically linked portable **Windows x64** `superccd2dng.exe` (~4.4 MB stripped, **zero external/non-OS DLLs**, all 6 built-in presets embedded in the binary) + native Linux binary.

---

## Module Map
| File(s) | Responsibility |
| --- | --- |
| `src/main.cpp` | Entry point: crash/signal logging, `--version`/`--help`, full CLI conversion mode (`SuperCCDEngine::process`), or FLTK GUI launch (`runSuperCcdFltkApp`). |
| `src/fltk/SuperCCDFltkApp.h/.cpp` | Complete FLTK 1.4.2 GUI: drag-and-drop file list, `FltkPreviewCanvas` (cached viewport tiles, zoom/pan, spot WB picker), `FltkHistogram`, EXIF readout bar, `FltkTransitionCurve`, segmented `S+R / S / R` independent channel editing, embedded presets, background worker thread (`Fl::lock`/`Fl::awake`), debounced `.superccd_settings.json` persistence. |
| `src/SuperCCDEngine.h/.cpp` | Pure-C++17 RAW pipeline: LibRaw dual-shot S/R unpacking, S/R plane alignment, highlight-headroom calibration, S+R merge, direct AMaZE demosaicing + full 12.3 MP (`~4287×2877`) native honeycomb Catmull-Rom 45° rectification, DCT noise reduction, rotation, per-channel scene caching (`m_baseScenes[3]` / `m_finalScenes[3]`), Native SuperCCD DNG export, single & dual-channel RGB24/RGB16 rendering. |
| `src/SuperCCDTypes.h` | Pure-C++17 core PODs (`RgbImage8`, `RgbImage16`, `ConversionSettings`, `SuperCCDMetadata`). |
| `src/SrMerge.h/.cpp` | S→R highlight transition math: `SmoothCurve`, `FilmicSoftKnee`, `HighlightPriority`, `SnrOptimal`, all 5 classic `s7raw` blend equations, LUT evaluators, `detectRCeiling()`, and `recommendAutoBlend()`. |
| `src/AmazeDemosaic.h/.cpp` & `third_party/libraw/amaze_demosaic_RT.cc` | Direct cache-tiled (`TS=160`) AMaZE demosaicer bypassing LibRaw's wrapper, with dynamic tile scheduling and all-zero diamond-corner tile skipping. |
| `src/SceneDenoise.h/.cpp` | Vectorized 8×8 butterfly orthonormal DCT luminance & chroma denoiser with fused 3-channel box blur and zero per-row heap allocations. |
| `src/SceneRender.h/.cpp` | Fast linear-to-sRGB Oklab/Rec.709 tone, color, sharpening, and highlight reconstruction renderer (`fastLog2`, `signedCubeRoot`, precomputed horizontal sampling tables, direct RGB24/RGB16 output). |
| `src/CfaPlaneAlignment.h/.cpp` | Sub-pixel / integer alignment between S and R CFA planes. |
| `src/SuperCCDNativeLayout.h/.cpp` | Lossless packing of the 45°-rotated diamond CFA into native SuperCCD `CFALayout = 2` DNG geometry. |
| `src/DngWriter.h/.cpp` | Pure-C++17 LibTIFF-based DNG (`CFALayout = 2` and 6 MP CFA), 16-bit RGB TIFF, and `fltk::jpeg`-based JPEG writer (`#ifdef HAVE_FLTK_JPEG`). |
| `src/ParallelProcessing.h` | Re-entrant persistent worker thread pool (`parallel::forRows`, `parallel::forRange`). |
| `src/PreviewPixelCorrection.h/.cpp` | Isolated outlier / hot-pixel suppression. |
| `src/JsonLite.h` | Minimal header-only JSON parser/serializer for presets and `.superccd_settings.json`. |
| `src/tests/*` | 6 standalone CTest suites (zero Qt/GUI dependencies). |

---

## Key Invariants & Gotchas

### 1. Native SuperCCD DNG (`CFALayout = 2`)
- `SuperCCDNativeLayout` packs the S3/S5 Pro diamond canvas into a lossless 16-bit `CFALayout = 2` DNG (`BaselineExposure` preserves highlight headroom).
- Always keep `native_superccd_dng_roundtrip_test` passing: it writes a real DNG via `DngWriter`, reads it back through LibTIFF and real LibRaw (`open_file` → `unpack` → `raw2image` → `dcraw_process`), and asserts bit-for-bit pixel equality plus correct `fuji_rotate` aspect ratio.

### 2. Independent S / R / S+R Channel Editing
- `App::channelDevelop[3]` stores separate `EditParams` for `0 = Merged`, `1 = S`, `2 = R`.
- When either S or R has custom edits (`SuperCCDEngine::hasCustomChannelEdits`), the `S+R` merged view renders in **dual-channel mode**: S and R scenes are composed with Merged edits via `SuperCCDEngine::composeEditParams()` and blended live in `FltkPreviewCanvas` using the active blend formula LUT (no scene rebuild required when dragging sliders).
- On DNG export, S and R channel exposure offsets propagate into `expSet.sExposureEv` and `expSet.rExposureEv`.

### 3. Highlight Reconstruction (Blown Magenta/Cyan Cast Fix)
- `SrMerge.cpp::detectRCeiling()` searches down to `0.60 * nominal` (with a 2.5× ratio check below 85%) so cameras whose R-plane clips below nominal white are detected accurately.
- `SuperCCDEngine.cpp` estimates `channelCeiling` using `srBlendWeight(1.0, mergeParams)` and composes `reconstructThreshold` / `reconstructNeutralize` in `composeEditParams()`.
- UI exposes `Highlight Recovery` toggle + `Threshold (50–99%)` + `Neutralize (0–100%)` per channel.

### 4. Blend Formulas, Auto Blend & Embedded Presets
- 9 built-in presets (`Default`, `Filmic Soft Knee`, `Highlight Priority (HDR)`, `SNR-Optimal (High ISO)`, `s7raw - Easy`, `s7raw - Linear`, `s7raw - Simple`, `s7raw - Type 1`, `s7raw - Type 2`) are embedded directly inside `SuperCCDFltkApp.cpp::builtinPresets()`.
- `recommendAutoBlend()` (wired to the **Auto Blend** GUI button and `--auto-blend` CLI flag) inspects the cached S/R raw planes (`sClippedFraction`, `sNearClipFraction`, 98th-percentile `rHeadroomEv`, and ISO) to select the optimal linear-CFA blend formula and transition parameters in <5 ms.
- External JSON presets in `<exe_dir>/presets/` are optional: if the user clicks **Save**, custom presets are written there and merged into the dropdown on scan (and external files override built-ins of the same name).

### 5. FLTK 1.4.2 & Cross-Compile Pitfalls
- **Menu escaping:** `Fl_Choice::add()` treats `/` as a submenu separator; escape `/` as `\/` if any label contains a slash.
- **Thread safety:** Always call `Fl::lock()` once at startup; background preview threads must never touch FLTK widgets directly—dispatch results to the UI thread via `Fl::awake()` with a monotonic `renderToken` to drop stale results.
- **MinGW cross-build `find_package(FLTK)`:** Keep `NO_CMAKE_FIND_ROOT_PATH` in `CMakeLists.txt` so `CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY` in a MinGW toolchain file does not block finding `FLTKConfig.cmake`.
- **Static Win64 linking:** Requires `-DLIBRAW_NODLL`, `-lws2_32` after `${LIBRAW_LIBRARY}`, and `-static -static-libgcc -static-libstdc++ -mwindows`. Always verify after Win64 builds that `x86_64-w64-mingw32-objdump -p superccd2dng.exe | grep "DLL Name:"` lists **only built-in Windows OS DLLs**.
- **FLTK bundled libjpeg:** `DngWriter::writeRgbJpeg()` requires `HAVE_FLTK_JPEG=1` and include paths `${FLTK_SRC_DIR}/jpeg` + `${FLTK_BUILD_DIR}/jpeg` (linked against `fltk::jpeg`).

---

## Build, Test & Packaging Commands

### Linux (Native Build + All 6 Unit Tests)
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

### Windows x64 (Static Single-File Cross-Build)
Default local dependency layout on the dev machine:
- FLTK 1.4.2 source & prebuilt static dirs: `../s7raw/third_party/{fltk-1.4.2,fltk-build-linux,fltk-build-win64}` (override via `-DFLTK_SRC_DIR=... -DFLTK_BUILD_DIR=...` if relocated).
- MinGW toolchain & static LibRaw/LibTIFF sysroot: `../win64-deps/toolchain-mingw64.cmake` and `../win64-deps/sysroot`.

```bash
cmake -S . -B build-win64 \
  -DCMAKE_TOOLCHAIN_FILE=../win64-deps/toolchain-mingw64.cmake \
  -DCMAKE_BUILD_TYPE=Release \
  -DLIBRAW_ROOT=../win64-deps/sysroot \
  -DTIFF_ROOT=../win64-deps/sysroot \
  -DCMAKE_CXX_FLAGS=-DLIBRAW_NODLL \
  -DBUILD_TESTING=OFF
cmake --build build-win64 -j$(nproc)
x86_64-w64-mingw32-strip --strip-unneeded build-win64/superccd2dng.exe

# Verify zero non-OS DLL imports:
x86_64-w64-mingw32-objdump -p build-win64/superccd2dng.exe | grep "DLL Name:"
```

### Packaging Portable Windows Release
Only `superccd2dng.exe` and `LICENSE` are needed (presets are embedded, zero DLLs):
```bash
mkdir -p dist/superccd2dng-windows-x64-2.2.0
cp build-win64/superccd2dng.exe LICENSE dist/superccd2dng-windows-x64-2.2.0/
(cd dist && zip -r -9 superccd2dng-windows-x64-2.2.0.zip superccd2dng-windows-x64-2.2.0)
```

### Updating the README Screenshot (Headless Linux via Xvfb)
`docs/screenshot.png` is captured at the default window size (`1320x820`) by running `./build/superccd2dng` under `xvfb-run -a -s "-screen 0 1320x820x24"` and grabbing the root window via X11 `XGetImage`.
