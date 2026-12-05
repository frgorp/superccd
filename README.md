# SuperCCD SR — FinePix S3 Pro / S5 Pro RAW Editor & DNG Converter

![SuperCCD SR Interface](docs/screenshot.png)

A lightweight, fast, native **FLTK 1.4** desktop & CLI tool built exclusively for **Fujifilm FinePix S3 Pro and S5 Pro** dual-pixel SuperCCD SR `.RAF` files.

Forked from [anibarro/superccd](https://github.com/anibarro/superccd), rewritten without Qt into a single self-contained statically linked Windows x64 executable (~4.4 MB, zero external DLLs) and native Linux binary.

## Key Features

- **Lossless Native SuperCCD DNG (`CFALayout = 2`) Export:** Packs the merged S+R diamond CFA grid losslessly into standard 16-bit DNG files compatible with Lightroom, Adobe Camera Raw, RawTherapee, and LibRaw.
- **Independent S, R, and S+R Channel Editing:** Edit the primary **S** (high-sensitivity shadows/midtones) and **R** (low-sensitivity highlight recovery) channels independently or together, then blend them live.
- **Smooth Curve + All 5 Classic `s7raw` Blend Equations:** Includes `Smooth Curve`, `s7raw Easy`, `s7raw Simple`, `s7raw Type 1`, `s7raw Type 2`, and `s7raw Linear` with a live transition curve preview and embedded presets.
- **Highlight Recovery Controls:** Per-channel highlight reconstruction toggle with `Threshold (50–99%)` and `Neutralize (0–100%)` to eliminate magenta/cyan clipped highlight casts.
- **High-Performance Pipeline:**
  - Persistent worker thread pool
  - Direct cache-tiled AMaZE demosaicing with empty-tile skipping
  - Vectorized 8×8 DCT luminance & chroma noise reduction
  - Cached viewport tile rendering with pan/zoom, spot WB picker, and live RGB histogram
  - Non-blocking background preview decoding and per-folder `.superccd_settings.json` persistence
- **Direct Image Export:** Save developed previews as JPEG or 16-bit TIFF.

## Building

### Dependencies
- CMake 3.16+, C++17 compiler
- FLTK 1.4.2 (static build)
- LibRaw (`libraw_r`)
- LibTIFF (`libtiff`)

### Linux
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DFLTK_SRC_DIR=/path/to/fltk-1.4.2 \
  -DFLTK_BUILD_DIR=/path/to/fltk-build-linux
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

### Windows x64 (MinGW-w64 Static Cross-Build)
```bash
cmake -S . -B build-win64 \
  -DCMAKE_TOOLCHAIN_FILE=/path/to/toolchain-mingw64.cmake \
  -DCMAKE_BUILD_TYPE=Release \
  -DFLTK_SRC_DIR=/path/to/fltk-1.4.2 \
  -DFLTK_BUILD_DIR=/path/to/fltk-build-win64 \
  -DLIBRAW_ROOT=/path/to/win64-sysroot \
  -DTIFF_ROOT=/path/to/win64-sysroot \
  -DCMAKE_CXX_FLAGS=-DLIBRAW_NODLL \
  -DBUILD_TESTING=OFF
cmake --build build-win64 -j$(nproc)
x86_64-w64-mingw32-strip --strip-unneeded build-win64/superccd2dng.exe
```

## CLI Usage

```bash
# Launch GUI (optionally opening a .RAF)
superccd2dng [photo.RAF]

# Convert via CLI to lossless Native SuperCCD DNG
superccd2dng input.RAF output.dng --native-superccd --blend-formula=s7-easy
```

Run `superccd2dng --help` for the full list of CLI flags.

## License & Attribution

See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
