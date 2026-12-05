#include "SuperCCDNativeLayout.h"
#include "ParallelProcessing.h"

#include <algorithm>
#include <cstddef>

namespace superccd {

bool computeNativeSuperCcdGeometry(int canvasWidth,
                                   int canvasHeight,
                                   int fujiWidth,
                                   NativeSuperCcdGeometry &geometry,
                                   std::string &error)
{
    geometry = NativeSuperCcdGeometry();
    error.clear();

    if (canvasWidth <= 0 || canvasHeight <= 0) {
        error = "Invalid diamond canvas dimensions.";
        return false;
    }
    if (fujiWidth <= 0) {
        error = "Missing or invalid Fuji Super CCD width metadata.";
        return false;
    }
    if (fujiWidth >= canvasWidth) {
        error = "Fuji Super CCD width must be smaller than the diamond canvas width.";
        return false;
    }

    // For a standard LibRaw diamond canvas, canvasHeight == canvasWidth - 1,
    // so both terms below equal (canvasWidth - fujiWidth). Taking the minimum
    // guarantees every mapped (r, c) stays inside [0, canvasHeight) x [0, canvasWidth).
    const int dngHeight = std::min(canvasWidth - fujiWidth, canvasHeight - fujiWidth + 1);
    if (dngHeight <= 0) {
        error = "Diamond canvas height is too small for the Fuji Super CCD width.";
        return false;
    }

    geometry.fujiWidth = fujiWidth;
    geometry.dngWidth = fujiWidth * 2;
    geometry.dngHeight = dngHeight;
    return true;
}

bool packDiamondCfaToNativeSuperCcd(const std::vector<uint16_t> &canvasCfa,
                                    int canvasWidth,
                                    int canvasHeight,
                                    int fujiWidth,
                                    std::vector<uint16_t> &nativeCfa,
                                    NativeSuperCcdGeometry &geometry,
                                    std::string &error)
{
    if (!computeNativeSuperCcdGeometry(canvasWidth, canvasHeight, fujiWidth, geometry, error)) {
        return false;
    }

    const size_t requiredCanvasPixels =
        static_cast<size_t>(canvasWidth) * static_cast<size_t>(canvasHeight);
    if (canvasCfa.size() < requiredCanvasPixels) {
        error = "Diamond CFA buffer is smaller than its declared dimensions.";
        return false;
    }

    const int dngWidth = geometry.dngWidth;
    const int dngHeight = geometry.dngHeight;
    nativeCfa.assign(static_cast<size_t>(dngWidth) * static_cast<size_t>(dngHeight), 0);

    parallel::forRows(dngHeight, 16, [&](int row, unsigned) {
        const size_t dstRowOffset = static_cast<size_t>(row) * static_cast<size_t>(dngWidth);
        const int baseR = fujiWidth - 1 + row;
        for (int col = 0; col < dngWidth; ++col) {
            const int r = baseR - (col >> 1);
            const int c = row + ((col + 1) >> 1);
            const size_t srcIndex =
                static_cast<size_t>(r) * static_cast<size_t>(canvasWidth) +
                static_cast<size_t>(c);
            nativeCfa[dstRowOffset + static_cast<size_t>(col)] = canvasCfa[srcIndex];
        }
    });

    return true;
}

bool unpackNativeSuperCcdToDiamondCfa(const std::vector<uint16_t> &nativeCfa,
                                      int dngWidth,
                                      int dngHeight,
                                      std::vector<uint16_t> &canvasCfa,
                                      int &canvasWidth,
                                      int &canvasHeight,
                                      int &fujiWidth,
                                      std::string &error)
{
    error.clear();
    if (dngWidth <= 0 || dngHeight <= 0 || (dngWidth & 1) != 0) {
        error = "Native Super CCD dimensions must be positive with an even width.";
        return false;
    }

    const size_t requiredNativePixels =
        static_cast<size_t>(dngWidth) * static_cast<size_t>(dngHeight);
    if (nativeCfa.size() < requiredNativePixels) {
        error = "Native Super CCD buffer is smaller than its declared dimensions.";
        return false;
    }

    fujiWidth = dngWidth >> 1;
    canvasWidth = dngHeight + fujiWidth;
    canvasHeight = canvasWidth - 1;
    canvasCfa.assign(static_cast<size_t>(canvasWidth) * static_cast<size_t>(canvasHeight), 0);

    for (int row = 0; row < dngHeight; ++row) {
        const size_t srcRowOffset = static_cast<size_t>(row) * static_cast<size_t>(dngWidth);
        for (int col = 0; col < dngWidth; ++col) {
            const int r = fujiWidth - 1 + row - (col >> 1);
            const int c = row + ((col + 1) >> 1);
            if (r >= 0 && r < canvasHeight && c >= 0 && c < canvasWidth) {
                canvasCfa[static_cast<size_t>(r) * static_cast<size_t>(canvasWidth) +
                          static_cast<size_t>(c)] =
                    nativeCfa[srcRowOffset + static_cast<size_t>(col)];
            }
        }
    }

    return true;
}

std::array<uint8_t, 8> nativeSuperCcdCfaPattern()
{
    // 2 rows x 4 columns in row-major order:
    //   Row 0: R G B G
    //   Row 1: B G R G
    return {0, 1, 2, 1, 2, 1, 0, 1};
}

std::array<double, 8> mapBlackLevelsToNativeSuperCcd(
    const std::array<double, 4> &diamondBlackLevels)
{
    // diamondBlackLevels is ordered {G1, B, R, G2} to match the 2x2 GBRG canvas.
    // Mapping into the 2x4 CFALayout=2 pattern (R G2 B G1 / B G1 R G2):
    const double g1 = diamondBlackLevels[0];
    const double b = diamondBlackLevels[1];
    const double r = diamondBlackLevels[2];
    const double g2 = diamondBlackLevels[3];
    return {r, g2, b, g1, b, g1, r, g2};
}

} // namespace superccd
