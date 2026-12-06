# SuperCCD SR — FinePix S3 Pro / S5 Pro RAW Editor & DNG Converter

![SuperCCD SR Interface](docs/screenshot.png)

A lightweight, fast, native **FLTK 1.4** desktop & CLI tool built exclusively for **Fujifilm FinePix S3 Pro and S5 Pro** dual-pixel SuperCCD SR `.RAF` files.

Forked from [anibarro/superccd](https://github.com/anibarro/superccd), rewritten without Qt into a single self-contained statically linked Windows x64 executable (~4.4 MB, zero external DLLs) and native Linux binary.

## Key Features

- **Lossless Native SuperCCD DNG (`CFALayout = 2`) Export:** Packs the merged S+R diamond CFA grid losslessly into standard 16-bit DNG files compatible with Lightroom, Adobe Camera Raw, RawTherapee, and LibRaw.
- **Independent S, R, and S+R Channel Editing:** Edit the primary **S** (high-sensitivity shadows/midtones) and **R** (low-sensitivity highlight recovery) channels independently or together, then blend them live.
- **9 S→R Blend Modes + One-Click Auto Blend:** Includes `Smooth Curve`, `Filmic Soft Knee` ($C^2$ quintic roll-off for skies/portraits), `Highlight Priority (HDR)`, `SNR-Optimal (High ISO)`, and 5 classic blend equations (`Easy`, `Simple`, `Type 1`, `Type 2`, `Linear`) — plus an **Auto Blend** analyzer that measures S clipping, R highlight headroom, and ISO to pick the optimal curve automatically.
- **Highlight Recovery Controls:** Per-channel highlight reconstruction toggle with `Threshold (50–99%)` and `Neutralize (0–100%)` to eliminate magenta/cyan clipped highlight casts.
- **High-Performance Pipeline:**
  - Persistent worker thread pool
  - Direct cache-tiled AMaZE demosaicing with empty-tile skipping and full **12.3 MP (`~4287×2877`)** native honeycomb 45° rectification (exact 1:1 photosite copy + Catmull-Rom bicubic gap reconstruction, preserving the √2× horizontal/vertical SuperCCD resolution boost)
  - Vectorized 8×8 DCT luminance & chroma noise reduction
  - Cached viewport tile rendering with pan/zoom, spot WB picker, EXIF readout, and live RGB histogram
  - Non-blocking background preview decoding and per-folder `.superccd_settings.json` persistence
- **Direct Image Export:** Save developed previews as JPEG or 16-bit TIFF.

## Preset & Channel Comparison Samples

All sample renders below (as well as the interface screenshot above) were generated directly from the **Fujifilm FinePix S5 Pro** RAW test file [`RAW_FUJI_S5PRO_V106.RAF`](http://www.rawsamples.ch/raws/fuji/s5pro/RAW_FUJI_S5PRO_V106.RAF) (`17 mm, f/2.8, 1/1500 s, ISO 100`), sourced from **[rawsamples.ch](http://www.rawsamples.ch/)** (`http://www.rawsamples.ch/raws/fuji/s5pro/RAW_FUJI_S5PRO_V106.RAF`). All samples use default Develop settings (As-Shot WB, 0 EV, Highlight Recovery 92%/60%, Luma/Chroma NR 50%).

### Sensor Channels & Auto Blend

| S Channel Only (Primary) | R Channel Only (Highlights) | Auto Blend (`Smooth Curve`, 0.2% clipped, +0.4 EV R) |
| :---: | :---: | :---: |
| ![S Channel Only](docs/samples/s_only.jpg) | ![R Channel Only](docs/samples/r_only.jpg) | ![Auto Blend](docs/samples/auto_blend.jpg) |

### Calibrated SuperCCD SR Presets

| Default (`Smooth Curve`) | Filmic Soft Knee | Highlight Priority (HDR) | SNR-Optimal (High ISO) |
| :---: | :---: | :---: | :---: |
| ![Default](docs/samples/preset_default.jpg) | ![Filmic Soft Knee](docs/samples/preset_filmic_soft_knee.jpg) | ![Highlight Priority (HDR)](docs/samples/preset_highlight_priority.jpg) | ![SNR-Optimal (High ISO)](docs/samples/preset_snr_optimal.jpg) |

### Classic Blend Presets

| Easy | Simple | Type 1 |
| :---: | :---: | :---: |
| ![Easy](docs/samples/preset_s7_easy.jpg) | ![Simple](docs/samples/preset_s7_simple.jpg) | ![Type 1](docs/samples/preset_s7_type1.jpg) |

| Type 2 | Linear | |
| :---: | :---: | :---: |
| ![Type 2](docs/samples/preset_s7_type2.jpg) | ![Linear](docs/samples/preset_s7_linear.jpg) | |

## Building

### Dependencies
- CMake 3.16+, C++17 compiler
- FLTK 1.4 (system install, prebuilt `-DFLTK_BUILD_DIR=...`, or auto-fetched with `-DSUPERCCD_FETCH_FLTK=ON`)
- LibRaw (`libraw-dev`)
- LibTIFF (`libtiff-dev`)
- libjpeg (`libjpeg-dev`, only needed if your FLTK build does not bundle `fltk::jpeg`)

### Linux
```bash
# Using system-installed FLTK 1.4 (or add -DSUPERCCD_FETCH_FLTK=ON to auto-download FLTK 1.4.2):
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure

# Or pointing at a prebuilt FLTK 1.4 directory:
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DFLTK_BUILD_DIR=/path/to/fltk-build
```

### Windows x64 (MinGW-w64 Static Cross-Build)
```bash
cmake -S . -B build-win64 \
  -DCMAKE_TOOLCHAIN_FILE=/path/to/toolchain-mingw64.cmake \
  -DCMAKE_BUILD_TYPE=Release \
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

# Convert via CLI to lossless Native SuperCCD DNG (using automatic blend analysis)
superccd2dng input.RAF output.dng --native-superccd --auto-blend

# Or export a developed 12.3 MP JPEG / 16-bit TIFF directly from the CLI
superccd2dng input.RAF output.jpg --blend-formula=filmic --start=0.76 --delay=0.38 --smoothness=0.55
superccd2dng input.RAF output.tif --auto-blend
```

Run `superccd2dng --help` for the full list of CLI flags.

## License & Attribution

- Software license and third-party notices: [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- Sample RAW file [`RAW_FUJI_S5PRO_V106.RAF`](http://www.rawsamples.ch/raws/fuji/s5pro/RAW_FUJI_S5PRO_V106.RAF) used for documentation previews courtesy of [rawsamples.ch](http://www.rawsamples.ch/).
