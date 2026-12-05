#include "SuperCCDNativeLayout.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

// Matches LibRaw's FC(row, col) macro for Bayer filters.
uint8_t librawColor(uint32_t filters, int r, int c)
{
    const uint8_t ch = static_cast<uint8_t>(
        (filters >> ((((r << 1) & 14) + (c & 1)) << 1)) & 3u);
    return ch == 3 ? 1 : ch;
}

uint16_t deterministicSample(int r, int c)
{
    const uint32_t h =
        static_cast<uint32_t>((r + 13) * 73856093u) ^
        static_cast<uint32_t>((c + 29) * 19349663u);
    return static_cast<uint16_t>(100u + (h % 60000u));
}

// Simulates LibRaw's raw2image() with fuji_layout = 1 (Fujifilm S3/S5 Pro RAF)
// and verifies that packing to native CFALayout = 2 and unpacking via LibRaw's
// fuji_layout = 0 transform is an exact, lossless bijection with identical
// diamond coverage and exact 2x4 CFA pattern alignment.
bool testFujiLayout1ToNativeLayout2RoundTrip(int fujiWidth, int dngHeight)
{
    const int canvasWidth = dngHeight + fujiWidth;
    const int canvasHeight = canvasWidth - 1;
    const uint32_t filters = (fujiWidth & 1) ? 0x94949494u : 0x49494949u;

    // Populate the diamond canvas using LibRaw's exact fuji_layout = 1 loop.
    std::vector<uint16_t> canvasFromRaf(
        static_cast<size_t>(canvasWidth) * static_cast<size_t>(canvasHeight), 0);
    std::vector<uint8_t> colorFromRaf(canvasFromRaf.size(), 0xFF);
    std::vector<uint8_t> populated(canvasFromRaf.size(), 0);

    size_t rafSamples = 0;
    for (int rowRaf = 0; rowRaf < dngHeight * 2; ++rowRaf) {
        for (int colRaf = 0; colRaf < fujiWidth; ++colRaf) {
            const int r = fujiWidth - 1 - colRaf + (rowRaf >> 1);
            const int c = colRaf + ((rowRaf + 1) >> 1);
            if (r < 0 || r >= canvasHeight || c < 0 || c >= canvasWidth) {
                std::fprintf(stderr, "RAF sample (%d,%d) mapped out of bounds to (%d,%d)\n",
                             rowRaf, colRaf, r, c);
                return false;
            }
            const size_t idx = static_cast<size_t>(r) * static_cast<size_t>(canvasWidth) +
                               static_cast<size_t>(c);
            if (populated[idx]) {
                std::fprintf(stderr, "Duplicate RAF mapping at canvas (%d,%d)\n", r, c);
                return false;
            }
            populated[idx] = 1;
            canvasFromRaf[idx] = deterministicSample(r, c);
            colorFromRaf[idx] = librawColor(filters, r, c);
            ++rafSamples;
        }
    }

    // Pack the diamond canvas into the native CFALayout = 2 staggered buffer.
    std::vector<uint16_t> nativeCfa;
    superccd::NativeSuperCcdGeometry geom;
    std::string error;
    if (!superccd::packDiamondCfaToNativeSuperCcd(canvasFromRaf,
                                                  canvasWidth,
                                                  canvasHeight,
                                                  fujiWidth,
                                                  nativeCfa,
                                                  geom,
                                                  error)) {
        std::fprintf(stderr, "packDiamondCfaToNativeSuperCcd failed: %s\n", error.c_str());
        return false;
    }

    if (geom.fujiWidth != fujiWidth ||
        geom.dngWidth != fujiWidth * 2 ||
        geom.dngHeight != dngHeight) {
        std::fprintf(stderr,
                     "unexpected geometry: got %dx%d (F=%d), expected %dx%d (F=%d)\n",
                     geom.dngWidth, geom.dngHeight, geom.fujiWidth,
                     fujiWidth * 2, dngHeight, fujiWidth);
        return false;
    }

    if (nativeCfa.size() != rafSamples) {
        std::fprintf(stderr, "sample count mismatch: native=%zu raf=%zu\n",
                     nativeCfa.size(), rafSamples);
        return false;
    }

    // Verify every single native pixel's color matches the 2x4 DNG CFAPattern
    // and that zero pixels were pulled from outside the RAF diamond.
    const std::array<uint8_t, 8> pattern = superccd::nativeSuperCcdCfaPattern();
    for (int row = 0; row < geom.dngHeight; ++row) {
        for (int col = 0; col < geom.dngWidth; ++col) {
            const int r = fujiWidth - 1 + row - (col >> 1);
            const int c = row + ((col + 1) >> 1);
            const size_t canvasIdx = static_cast<size_t>(r) * static_cast<size_t>(canvasWidth) +
                                     static_cast<size_t>(c);
            const size_t nativeIdx = static_cast<size_t>(row) * static_cast<size_t>(geom.dngWidth) +
                                     static_cast<size_t>(col);
            if (!populated[canvasIdx]) {
                std::fprintf(stderr,
                             "native (%d,%d) sampled unpopulated diamond site (%d,%d)\n",
                             row, col, r, c);
                return false;
            }
            if (nativeCfa[nativeIdx] != canvasFromRaf[canvasIdx]) {
                std::fprintf(stderr, "value mismatch at native (%d,%d)\n", row, col);
                return false;
            }
            const uint8_t expectedColor = pattern[(row & 1) * 4 + (col & 3)];
            if (colorFromRaf[canvasIdx] != expectedColor) {
                std::fprintf(stderr,
                             "CFA color mismatch at native (%d,%d) (F=%d): got %u, expected %u\n",
                             row, col, fujiWidth, colorFromRaf[canvasIdx], expectedColor);
                return false;
            }
        }
    }

    // Unpack using LibRaw's fuji_layout = 0 transform and verify exact equality.
    std::vector<uint16_t> unpackedCanvas;
    int unpackedW = 0;
    int unpackedH = 0;
    int unpackedF = 0;
    if (!superccd::unpackNativeSuperCcdToDiamondCfa(nativeCfa,
                                                    geom.dngWidth,
                                                    geom.dngHeight,
                                                    unpackedCanvas,
                                                    unpackedW,
                                                    unpackedH,
                                                    unpackedF,
                                                    error)) {
        std::fprintf(stderr, "unpackNativeSuperCcdToDiamondCfa failed: %s\n", error.c_str());
        return false;
    }

    if (unpackedW != canvasWidth || unpackedH != canvasHeight || unpackedF != fujiWidth) {
        std::fprintf(stderr,
                     "unpacked dimensions mismatch: got %dx%d (F=%d), expected %dx%d (F=%d)\n",
                     unpackedW, unpackedH, unpackedF, canvasWidth, canvasHeight, fujiWidth);
        return false;
    }

    if (unpackedCanvas != canvasFromRaf) {
        std::fprintf(stderr, "round-trip canvas differs from original RAF diamond\n");
        return false;
    }

    return true;
}

// Verifies upright landscape orientation and DNG CFALayout = 2 stagger direction:
// 1-based even columns (0-based odd columns) are offset down by 1/2 DNG row.
bool testOrientationAndStaggerGeometry()
{
    const int F = 20;
    const int H = 14;
    const int W = 2 * F;

    auto rectifiedXY = [F](int row, int col, int &x, int &y) {
        const int r = F - 1 + row - (col >> 1);
        const int c = row + ((col + 1) >> 1);
        // Same upright landscape rectification used by SuperCCDProcessor.
        x = F - r + c;
        y = r + c - F;
    };

    int tlX = 0, tlY = 0;
    int trX = 0, trY = 0;
    int blX = 0, blY = 0;
    int brX = 0, brY = 0;
    rectifiedXY(0, 0, tlX, tlY);
    rectifiedXY(0, W - 1, trX, trY);
    rectifiedXY(H - 1, 0, blX, blY);
    rectifiedXY(H - 1, W - 1, brX, brY);

    if (!(tlX < trX && blX < brX && tlY < blY && trY < brY)) {
        std::fprintf(stderr,
                     "orientation check failed: TL=(%d,%d) TR=(%d,%d) BL=(%d,%d) BR=(%d,%d)\n",
                     tlX, tlY, trX, trY, blX, blY, brX, brY);
        return false;
    }

    // Check DNG CFALayout = 2 stagger:
    // Moving 1 row down increases y by +2; moving from col=0 to col=1 increases y by +1 (+1/2 row).
    int x00 = 0, y00 = 0, x01 = 0, y01 = 0, x10 = 0, y10 = 0;
    rectifiedXY(0, 0, x00, y00);
    rectifiedXY(0, 1, x01, y01);
    rectifiedXY(1, 0, x10, y10);

    if (x01 - x00 != 1 || y10 - y00 != 2 || y01 - y00 != 1) {
        std::fprintf(stderr,
                     "CFALayout=2 stagger mismatch: dx=%d dy_row=%d dy_col1=%d\n",
                     x01 - x00, y10 - y00, y01 - y00);
        return false;
    }

    return true;
}

bool testBlackLevelMapping()
{
    // Diamond GBRG black levels: {G1, B, R, G2}
    const std::array<double, 4> diamond = {101.0, 102.0, 103.0, 104.0};
    const std::array<double, 8> mapped = superccd::mapBlackLevelsToNativeSuperCcd(diamond);
    // Expected 2x4 order: R, G2, B, G1 / B, G1, R, G2
    const std::array<double, 8> expected = {
        103.0, 104.0, 102.0, 101.0,
        102.0, 101.0, 103.0, 104.0};
    for (size_t i = 0; i < 8; ++i) {
        if (std::abs(mapped[i] - expected[i]) > 1e-9) {
            std::fprintf(stderr, "black level mismatch at %zu: got %.1f expected %.1f\n",
                         i, mapped[i], expected[i]);
            return false;
        }
    }
    return true;
}

bool testValidationErrors()
{
    superccd::NativeSuperCcdGeometry geom;
    std::string error;
    if (superccd::computeNativeSuperCcdGeometry(100, 99, 0, geom, error)) {
        std::fprintf(stderr, "expected failure for fujiWidth=0\n");
        return false;
    }
    if (superccd::computeNativeSuperCcdGeometry(100, 99, 100, geom, error)) {
        std::fprintf(stderr, "expected failure for fujiWidth>=canvasWidth\n");
        return false;
    }

    std::vector<uint16_t> small(10, 0);
    std::vector<uint16_t> out;
    if (superccd::packDiamondCfaToNativeSuperCcd(small, 20, 19, 12, out, geom, error)) {
        std::fprintf(stderr, "expected failure for undersized canvas buffer\n");
        return false;
    }

    int cw = 0, ch = 0, fw = 0;
    if (superccd::unpackNativeSuperCcdToDiamondCfa(small, 3, 2, out, cw, ch, fw, error)) {
        std::fprintf(stderr, "expected failure for odd native width\n");
        return false;
    }
    return true;
}

} // namespace

int main()
{
    // Small even & odd fujiWidth cases
    if (!testFujiLayout1ToNativeLayout2RoundTrip(16, 12) ||
        !testFujiLayout1ToNativeLayout2RoundTrip(17, 13)) {
        return 1;
    }

    // Full-resolution Fujifilm FinePix S3 Pro / S5 Pro dimensions:
    // fujiWidth = 2144 -> dng = 4288 x 1440 (6,174,720 photosites), canvas = 3584 x 3583
    if (!testFujiLayout1ToNativeLayout2RoundTrip(2144, 1440)) {
        return 1;
    }

    // Odd fujiWidth full-scale case (e.g., secondary R shot with fujiWidth = 2143)
    if (!testFujiLayout1ToNativeLayout2RoundTrip(2143, 1440)) {
        return 1;
    }

    if (!testOrientationAndStaggerGeometry() ||
        !testBlackLevelMapping() ||
        !testValidationErrors()) {
        return 1;
    }

    std::printf("All SuperCCDNativeLayout tests passed.\n");
    return 0;
}
