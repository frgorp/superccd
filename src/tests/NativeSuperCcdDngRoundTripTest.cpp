#include "DngWriter.h"
#include "SuperCCDNativeLayout.h"

#include <libraw/libraw.h>
#include <tiffio.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace {

uint8_t librawColor(uint32_t filters, int r, int c)
{
    const uint8_t ch = static_cast<uint8_t>(
        (filters >> ((((r << 1) & 14) + (c & 1)) << 1)) & 3u);
    return ch == 3 ? 1 : ch;
}

uint16_t deterministicSample(int r, int c)
{
    const uint32_t h =
        static_cast<uint32_t>((r + 17) * 73856093u) ^
        static_cast<uint32_t>((c + 31) * 19349663u);
    return static_cast<uint16_t>(500u + (h % 60000u));
}

bool verifyRoundTripWithLibRaw(int fujiWidth, int dngHeight)
{
    const int canvasWidth = dngHeight + fujiWidth;
    const int canvasHeight = canvasWidth - 1;
    const uint32_t expectedFilters = (fujiWidth & 1) ? 0x94949494u : 0x49494949u;

    // 1. Build a diamond canvas using LibRaw's fuji_layout=1 S3/S5 Pro mapping.
    std::vector<uint16_t> originalCanvas(
        static_cast<size_t>(canvasWidth) * static_cast<size_t>(canvasHeight), 0);
    for (int rowRaf = 0; rowRaf < dngHeight * 2; ++rowRaf) {
        for (int colRaf = 0; colRaf < fujiWidth; ++colRaf) {
            const int r = fujiWidth - 1 - colRaf + (rowRaf >> 1);
            const int c = colRaf + ((rowRaf + 1) >> 1);
            originalCanvas[static_cast<size_t>(r) * static_cast<size_t>(canvasWidth) +
                           static_cast<size_t>(c)] = deterministicSample(r, c);
        }
    }

    // 2. Pack into native CFALayout=2 Super CCD grid.
    std::vector<uint16_t> nativeCfa;
    superccd::NativeSuperCcdGeometry geom;
    std::string packError;
    if (!superccd::packDiamondCfaToNativeSuperCcd(originalCanvas,
                                                  canvasWidth,
                                                  canvasHeight,
                                                  fujiWidth,
                                                  nativeCfa,
                                                  geom,
                                                  packError)) {
        std::fprintf(stderr, "pack failed: %s\n", packError.c_str());
        return false;
    }

    // 3. Write an actual native Super CCD DNG via DngWriter.
    SuperCCDMetadata meta;
    meta.make = "FUJIFILM";
    meta.model = "FinePix S5Pro";
    meta.software = "superccd2dng test";
    meta.dateTime = "2026:12:05 03:45:00";
    meta.iso = 200;
    meta.shutter = 1.0 / 250.0;
    meta.aperture = 5.6;
    meta.focalLength = 50.0;
    meta.whiteLevel = 65535;
    meta.blackLevels = {0.0, 0.0, 0.0, 0.0};
    meta.hasBlackLevels = false;
    meta.asShotNeutral = {0.5, 1.0, 0.6};
    meta.hasAsShotNeutral = true;
    meta.colorMatrix1 = {
        1.23, -0.51, -0.10,
        -0.48, 1.32, 0.19,
        -0.07, 0.14, 0.65};
    meta.hasColorMatrix1 = true;
    meta.baselineExposure = 1.5;
    meta.hasBaselineExposure = true;
    meta.fujiWidth = fujiWidth;

    namespace fs = std::filesystem;
    const std::string dngPath = (fs::temp_directory_path() /
        ("superccd_native_roundtrip_" + std::to_string(geom.dngWidth) + "x" +
         std::to_string(geom.dngHeight) + ".dng")).string();
    std::error_code ec;
    fs::remove(dngPath, ec);

    std::string writeError;
    if (!DngWriter::writeNativeSuperCcdDng(dngPath,
                                           nativeCfa,
                                           geom.dngWidth,
                                           geom.dngHeight,
                                           16,
                                           meta,
                                           writeError)) {
        std::fprintf(stderr, "writeNativeSuperCcdDng failed: %s\n", writeError.c_str());
        return false;
    }

    // 4. Verify DNG tags directly with LibTIFF.
    TIFF *tif = TIFFOpen(dngPath.c_str(), "r");
    if (!tif) {
        std::fprintf(stderr, "TIFFOpen failed on written DNG\n");
        fs::remove(dngPath, ec);
        return false;
    }
    uint32_t tw = 0, th = 0;
    TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &tw);
    TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &th);
    TIFFClose(tif);
    if (static_cast<int>(tw) != geom.dngWidth || static_cast<int>(th) != geom.dngHeight) {
        std::fprintf(stderr, "TIFF dimensions mismatch: got %ux%u expected %dx%d\n",
                     tw, th, geom.dngWidth, geom.dngHeight);
        fs::remove(dngPath, ec);
        return false;
    }

    // 5. Open and decode the DNG using real LibRaw.
    auto raw = std::make_unique<LibRaw>();
    int rc = raw->open_file(dngPath.c_str());
    if (rc != LIBRAW_SUCCESS) {
        std::fprintf(stderr, "LibRaw open_file failed: %s\n", libraw_strerror(rc));
        fs::remove(dngPath, ec);
        return false;
    }

    const int readFujiWidth = raw->get_internal_data_pointer()->internal_output_params.fuji_width;
    const uint32_t readFilters = raw->imgdata.idata.filters;
    const int readWidth = raw->imgdata.sizes.width;
    const int readHeight = raw->imgdata.sizes.height;
    const float readBaseline = raw->imgdata.color.dng_levels.baseline_exposure;

    if (readFujiWidth != fujiWidth) {
        std::fprintf(stderr, "LibRaw fuji_width mismatch: got %d expected %d\n",
                     readFujiWidth, fujiWidth);
        fs::remove(dngPath, ec);
        return false;
    }
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 2; ++c) {
            if (librawColor(readFilters, r, c) != librawColor(expectedFilters, r, c)) {
                std::fprintf(stderr, "LibRaw filters mismatch: got 0x%08x expected 0x%08x (equivalent RGB)\n",
                             readFilters, expectedFilters);
                fs::remove(dngPath, ec);
                return false;
            }
        }
    }
    if (readWidth != canvasWidth || readHeight != canvasHeight) {
        std::fprintf(stderr, "LibRaw canvas dimensions mismatch: got %dx%d expected %dx%d\n",
                     readWidth, readHeight, canvasWidth, canvasHeight);
        fs::remove(dngPath, ec);
        return false;
    }
    if (std::abs(readBaseline - 1.5f) > 1e-3f) {
        std::fprintf(stderr, "LibRaw baseline_exposure mismatch: got %.4f expected 1.5\n",
                     readBaseline);
        fs::remove(dngPath, ec);
        return false;
    }

    rc = raw->unpack();
    if (rc != LIBRAW_SUCCESS) {
        std::fprintf(stderr, "LibRaw unpack failed: %s\n", libraw_strerror(rc));
        fs::remove(dngPath, ec);
        return false;
    }

    rc = raw->raw2image();
    if (rc != LIBRAW_SUCCESS) {
        std::fprintf(stderr, "LibRaw raw2image failed: %s\n", libraw_strerror(rc));
        fs::remove(dngPath, ec);
        return false;
    }

    // 6. Verify bit-for-bit equality across the entire diamond canvas!
    for (int r = 0; r < canvasHeight; ++r) {
        for (int c = 0; c < canvasWidth; ++c) {
            const size_t idx = static_cast<size_t>(r) * static_cast<size_t>(canvasWidth) +
                               static_cast<size_t>(c);
            uint16_t gotVal = 0;
            int gotCh = -1;
            for (int ch = 0; ch < 4; ++ch) {
                if (raw->imgdata.image[idx][ch] != 0) {
                    gotVal = raw->imgdata.image[idx][ch];
                    gotCh = ch;
                    break;
                }
            }
            if (gotVal != originalCanvas[idx]) {
                std::fprintf(stderr,
                             "LibRaw pixel mismatch at (%d,%d): got %u expected %u\n",
                             r, c, gotVal, originalCanvas[idx]);
                fs::remove(dngPath, ec);
                return false;
            }
            if (gotVal != 0) {
                const uint8_t gotColor = (gotCh == 3) ? 1 : static_cast<uint8_t>(gotCh);
                const uint8_t expColor = librawColor(expectedFilters, r, c);
                if (gotColor != expColor) {
                    std::fprintf(stderr,
                                 "LibRaw channel mismatch at (%d,%d): got %u expected %u\n",
                                 r, c, gotColor, expColor);
                    fs::remove(dngPath, ec);
                    return false;
                }
            }
        }
    }

    // 7. Open a fresh LibRaw instance and run the full native SuperCCD demosaic
    //    + fuji_rotate pipeline (confirming upright ~3:2 aspect ratio output).
    auto rawProc = std::make_unique<LibRaw>();
    rawProc->imgdata.params.use_fuji_rotate = 1;
    rawProc->imgdata.params.output_bps = 16;
    rc = rawProc->open_file(dngPath.c_str());
    if (rc != LIBRAW_SUCCESS) {
        std::fprintf(stderr, "LibRaw (proc) open_file failed: %s\n", libraw_strerror(rc));
        fs::remove(dngPath, ec);
        return false;
    }
    rc = rawProc->unpack();
    if (rc != LIBRAW_SUCCESS) {
        std::fprintf(stderr, "LibRaw (proc) unpack failed: %s\n", libraw_strerror(rc));
        fs::remove(dngPath, ec);
        return false;
    }
    rc = rawProc->dcraw_process();
    if (rc != LIBRAW_SUCCESS) {
        std::fprintf(stderr, "LibRaw dcraw_process failed: %s\n", libraw_strerror(rc));
        fs::remove(dngPath, ec);
        return false;
    }
    libraw_processed_image_t *memImg = rawProc->dcraw_make_mem_image(&rc);
    if (!memImg || rc != LIBRAW_SUCCESS) {
        std::fprintf(stderr, "LibRaw dcraw_make_mem_image failed: %s\n", libraw_strerror(rc));
        fs::remove(dngPath, ec);
        return false;
    }
    const int processedW = memImg->width;
    const int processedH = memImg->height;
    LibRaw::dcraw_clear_mem(memImg);

    const double expectedAspect = static_cast<double>(geom.dngWidth) /
                                  static_cast<double>(geom.dngHeight * 2);
    const double actualAspect = static_cast<double>(processedW) /
                                static_cast<double>(processedH);
    if (std::abs(actualAspect - expectedAspect) > 0.03) {
        std::fprintf(stderr,
                     "LibRaw fuji_rotate aspect ratio mismatch: %dx%d (%.4f) vs expected %.4f\n",
                     processedW, processedH, actualAspect, expectedAspect);
        fs::remove(dngPath, ec);
        return false;
    }

    std::printf("PASS: native SuperCCD DNG (%dx%d, F=%d) -> LibRaw diamond (%dx%d, filters=0x%08x, baseline=%.2f) -> fuji_rotate (%dx%d)\n",
                geom.dngWidth, geom.dngHeight, fujiWidth,
                readWidth, readHeight, readFilters, readBaseline,
                processedW, processedH);

    fs::remove(dngPath, ec);
    return true;
}

} // namespace

int main()
{
    // Test both even and odd fujiWidth, including realistic S3/S5 Pro aspect ratio.
    if (!verifyRoundTripWithLibRaw(64, 44) ||
        !verifyRoundTripWithLibRaw(65, 44)) {
        return 1;
    }
    return 0;
}
