#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "SuperCCDEngine.h"
#include "AmazeDemosaic.h"
#include "CfaPlaneAlignment.h"
#include "DngWriter.h"
#include "ParallelProcessing.h"
#include "PreviewPixelCorrection.h"
#include "SceneDenoise.h"
#include "SuperCCDNativeLayout.h"

#include <libraw/libraw.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <future>
#include <limits>
#include <memory>

namespace {

constexpr int kDualWeightLutSize = 1024;

bool statFile(const std::string &path, std::int64_t &mtime, std::uint64_t &size)
{
    std::error_code ec;
    const std::filesystem::path p(path);
    if (!std::filesystem::exists(p, ec) || ec) {
        return false;
    }
    size = std::filesystem::file_size(p, ec);
    if (ec) {
        return false;
    }
    const auto ft = std::filesystem::last_write_time(p, ec);
    if (ec) {
        mtime = 0;
    } else {
        mtime = static_cast<std::int64_t>(ft.time_since_epoch().count());
    }
    return true;
}

void quantizeMerged(const std::vector<float> &merged,
                    double outputRange,
                    std::vector<uint16_t> &codes)
{
    codes.resize(merged.size());
    const float scale = static_cast<float>(65535.0 / std::max(outputRange, 1.0));
    superccd::parallel::forRanges(0, merged.size(), 131072, [&](size_t begin, size_t end, unsigned) {
        for (size_t i = begin; i < end; ++i) {
            codes[i] = static_cast<uint16_t>(std::min(merged[i] * scale + 0.5f, 65535.0f));
        }
    });
}

void suppressFalseColor(std::vector<float> &rgb, int width, int height)
{
    if (width < 8 || height < 8) {
        return;
    }
    const size_t pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
    constexpr float kFloor = 1.0f / 8192.0f;

    std::vector<float> logGreen(pixelCount);
    std::vector<float> chromaRed(pixelCount);
    std::vector<float> chromaBlue(pixelCount);
    superccd::parallel::forRows(height, 8, [&](int y, unsigned) {
        for (int x = 0; x < width; ++x) {
            const size_t index = static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x);
            const float green = std::log2(std::max(rgb[index * 3 + 1], kFloor));
            logGreen[index] = green;
            chromaRed[index] = std::log2(std::max(rgb[index * 3 + 0], kFloor)) - green;
            chromaBlue[index] = std::log2(std::max(rgb[index * 3 + 2], kFloor)) - green;
        }
    });

    struct ChromaTap {
        int dx;
        int dy;
        std::ptrdiff_t offset;
        float weight;
    };
    constexpr int kRadius = 3;
    std::vector<ChromaTap> taps;
    for (int dy = -kRadius; dy <= kRadius; ++dy) {
        for (int dx = -kRadius; dx <= kRadius; ++dx) {
            const int distance = std::abs(dx) + std::abs(dy);
            if (distance <= kRadius) {
                taps.push_back({dx, dy,
                                static_cast<std::ptrdiff_t>(dy) * width + dx,
                                static_cast<float>(kRadius + 1 - distance)});
            }
        }
    }

    superccd::parallel::forRows(height, 8, [&](int y, unsigned) {
        for (int x = 0; x < width; ++x) {
            const size_t index = static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x);
            const float center = logGreen[index];
            const float level = rgb[index * 3 + 1];
            const float edgeLimit = std::min(0.08f + 0.002f / std::max(level, kFloor), 2.0f);

            float sumRed = 0.0f;
            float sumBlue = 0.0f;
            float sumWeight = 0.0f;
            const bool interior = x >= kRadius && x < width - kRadius &&
                                  y >= kRadius && y < height - kRadius;
            for (const ChromaTap &tap : taps) {
                const size_t neighbor = interior
                    ? static_cast<size_t>(static_cast<std::ptrdiff_t>(index) + tap.offset)
                    : static_cast<size_t>(std::clamp(y + tap.dy, 0, height - 1)) *
                          static_cast<size_t>(width) +
                      static_cast<size_t>(std::clamp(x + tap.dx, 0, width - 1));
                if (std::abs(logGreen[neighbor] - center) > edgeLimit) {
                    continue;
                }
                sumRed += chromaRed[neighbor] * tap.weight;
                sumBlue += chromaBlue[neighbor] * tap.weight;
                sumWeight += tap.weight;
            }
            if (sumWeight <= 0.0f) {
                continue;
            }

            const float filteredRed = sumRed / sumWeight;
            const float filteredBlue = sumBlue / sumWeight;
            const float deviation = std::max(std::abs(chromaRed[index] - filteredRed),
                                             std::abs(chromaBlue[index] - filteredBlue));
            const float strength = 0.55f + 0.40f * std::min(deviation / 0.05f, 1.0f);
            const float mixedRed = chromaRed[index] + (filteredRed - chromaRed[index]) * strength;
            const float mixedBlue = chromaBlue[index] + (filteredBlue - chromaBlue[index]) * strength;

            float *pixel = rgb.data() + index * 3;
            const float before = pixel[0] + 2.0f * pixel[1] + pixel[2];
            const float green = std::exp2(center);
            const float red = green * std::exp2(mixedRed);
            const float blue = green * std::exp2(mixedBlue);
            const float after = red + 2.0f * green + blue;
            if (after > 0.0f && before > 0.0f) {
                const float scale = before / after;
                pixel[0] = red * scale;
                pixel[1] = green * scale;
                pixel[2] = blue * scale;
            }
        }
    });
}

bool demosaicToRectified(const std::vector<float> &cfa,
                         int width,
                         int height,
                         const SuperCCDMetadata &metadata,
                         double nominalWhite,
                         const std::array<double, 3> &whiteBalance,
                         std::vector<float> &rectifiedRgb,
                         int &rectWidthOut,
                         int &rectHeightOut,
                         std::string &error)
{
    const size_t sourcePixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
    if (width < 2 || height < 2 || cfa.size() < sourcePixelCount) {
        error = "Invalid merged CFA data.";
        return false;
    }

    enum class CfaColor { Red, Green, Blue };
    auto colorAt = [](int x, int y) -> CfaColor {
        if ((y & 1) == 0) {
            return (x & 1) == 0 ? CfaColor::Green : CfaColor::Blue;
        }
        return (x & 1) == 0 ? CfaColor::Red : CfaColor::Green;
    };

    const float blackScale = static_cast<float>(1.0 / std::max(nominalWhite, 1.0));
    const float greenBlack = metadata.hasBlackLevels
        ? static_cast<float>((metadata.blackLevels[0] + metadata.blackLevels[3]) * 0.5) * blackScale
        : 0.0f;
    const float blueBlack = metadata.hasBlackLevels
        ? static_cast<float>(metadata.blackLevels[1]) * blackScale : 0.0f;
    const float redBlack = metadata.hasBlackLevels
        ? static_cast<float>(metadata.blackLevels[2]) * blackScale : 0.0f;
    const float redGain = static_cast<float>(whiteBalance[0]);
    const float greenGain = static_cast<float>(whiteBalance[1]);
    const float blueGain = static_cast<float>(whiteBalance[2]);

    std::vector<float> balanced(sourcePixelCount);
    superccd::parallel::forRows(height, 16, [&](int y, unsigned) {
        const size_t rowOffset = static_cast<size_t>(y) * static_cast<size_t>(width);
        const float evenBlack = (y & 1) == 0 ? greenBlack : redBlack;
        const float evenGain = (y & 1) == 0 ? greenGain : redGain;
        const float oddBlack = (y & 1) == 0 ? blueBlack : greenBlack;
        const float oddGain = (y & 1) == 0 ? blueGain : greenGain;
        for (int x = 0; x < width; ++x) {
            const size_t index = rowOffset + static_cast<size_t>(x);
            balanced[index] = (x & 1) == 0
                ? std::max(0.0f, cfa[index] - evenBlack) * evenGain
                : std::max(0.0f, cfa[index] - oddBlack) * oddGain;
        }
    });

    auto sample = [&](int x, int y) -> float {
        x = std::clamp(x, 0, width - 1);
        y = std::clamp(y, 0, height - 1);
        return balanced[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)];
    };

    const int fujiWidth = metadata.fujiWidth > 0 ? metadata.fujiWidth : width / 2;
    const int rectWidth = fujiWidth * 2 + 1;
    const int rectHeight = (height - fujiWidth) * 2 + 1;
    if (rectWidth <= 0 || rectHeight <= 0) {
        error = "Invalid Fuji sensor geometry.";
        return false;
    }

    std::vector<float> green(sourcePixelCount, 0.0f);
    superccd::parallel::forRows(height, 8, [&](int y, unsigned) {
        constexpr int kMargin = 3;
        const int first = std::max(std::abs(fujiWidth - y) - kMargin, 0);
        const int last = std::min({width,
                                   rectHeight + fujiWidth - y + kMargin,
                                   rectWidth - fujiWidth + y + kMargin});
        for (int x = first; x < last; ++x) {
            const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x);
            const float center = sample(x, y);
            if (colorAt(x, y) == CfaColor::Green) {
                green[idx] = center;
                continue;
            }
            const bool haveH = x > 0 && x + 1 < width;
            const bool haveV = y > 0 && y + 1 < height;
            float horiz = 0.0f, vert = 0.0f, gradH = 0.0f, gradV = 0.0f;
            if (haveH) {
                const float l = sample(x - 1, y), r = sample(x + 1, y);
                horiz = (l + r) * 0.5f;
                gradH = std::abs(l - r);
                if (x > 1 && x + 2 < width) {
                    const float l2 = sample(x - 2, y), r2 = sample(x + 2, y);
                    horiz = std::clamp(horiz + (2.0f * center - l2 - r2) * 0.25f, std::min(l, r), std::max(l, r));
                    gradH += std::abs(2.0f * center - l2 - r2);
                }
            }
            if (haveV) {
                const float u = sample(x, y - 1), d = sample(x, y + 1);
                vert = (u + d) * 0.5f;
                gradV = std::abs(u - d);
                if (y > 1 && y + 2 < height) {
                    const float u2 = sample(x, y - 2), d2 = sample(x, y + 2);
                    vert = std::clamp(vert + (2.0f * center - u2 - d2) * 0.25f, std::min(u, d), std::max(u, d));
                    gradV += std::abs(2.0f * center - u2 - d2);
                }
            }
            if (haveH && haveV) {
                green[idx] = gradH < gradV ? horiz : (gradV < gradH ? vert : (horiz + vert) * 0.5f);
            } else if (haveH) {
                green[idx] = horiz;
            } else if (haveV) {
                green[idx] = vert;
            } else {
                green[idx] = center;
            }
        }
    });

    const size_t rectPixelCount = static_cast<size_t>(rectWidth) * static_cast<size_t>(rectHeight);
    rectifiedRgb.assign(rectPixelCount * 3, 0.0f);
    std::vector<uint8_t> rectifiedMask(rectPixelCount, 0);

    auto greenAt = [&](int x, int y) -> float {
        x = std::clamp(x, 0, width - 1);
        y = std::clamp(y, 0, height - 1);
        return green[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)];
    };
    auto axisDiff = [&](int x, int y, int dx, int dy) -> float {
        float sum = 0.0f;
        int cnt = 0;
        if (x - dx >= 0 && x - dx < width && y - dy >= 0 && y - dy < height) {
            sum += sample(x - dx, y - dy) - greenAt(x - dx, y - dy);
            ++cnt;
        }
        if (x + dx >= 0 && x + dx < width && y + dy >= 0 && y + dy < height) {
            sum += sample(x + dx, y + dy) - greenAt(x + dx, y + dy);
            ++cnt;
        }
        return cnt > 0 ? sum / static_cast<float>(cnt) : 0.0f;
    };
    auto diagDiff = [&](int x, int y) -> float {
        if (x > 0 && x + 1 < width && y > 0 && y + 1 < height) {
            const float nw = sample(x - 1, y - 1), se = sample(x + 1, y + 1);
            const float ne = sample(x + 1, y - 1), sw = sample(x - 1, y + 1);
            const float bs = ((nw - greenAt(x - 1, y - 1)) + (se - greenAt(x + 1, y + 1))) * 0.5f;
            const float sl = ((ne - greenAt(x + 1, y - 1)) + (sw - greenAt(x - 1, y + 1))) * 0.5f;
            const float gBs = std::abs(nw - se) + std::abs(greenAt(x - 1, y - 1) - greenAt(x + 1, y + 1));
            const float gSl = std::abs(ne - sw) + std::abs(greenAt(x + 1, y - 1) - greenAt(x - 1, y + 1));
            return gBs < gSl ? bs : (gSl < gBs ? sl : (bs + sl) * 0.5f);
        }
        float sum = 0.0f;
        int cnt = 0;
        for (int dy = -1; dy <= 1; dy += 2) {
            for (int dx = -1; dx <= 1; dx += 2) {
                if (x + dx >= 0 && x + dx < width && y + dy >= 0 && y + dy < height) {
                    sum += sample(x + dx, y + dy) - greenAt(x + dx, y + dy);
                    ++cnt;
                }
            }
        }
        return cnt > 0 ? sum / static_cast<float>(cnt) : 0.0f;
    };

    superccd::parallel::forRows(height, 8, [&](int row, unsigned) {
        const int start = std::abs(fujiWidth - row);
        const int end = std::min({width, rectHeight + fujiWidth - row, rectWidth - fujiWidth + row});
        for (int col = start; col < end; ++col) {
            const int y = row + col - fujiWidth;
            const int x = fujiWidth - row + col;
            if (x < 0 || x >= rectWidth || y < 0 || y >= rectHeight) continue;
            const size_t rectIdx = static_cast<size_t>(y) * static_cast<size_t>(rectWidth) + static_cast<size_t>(x);
            const float center = sample(col, row);
            const float g = greenAt(col, row);
            float r = 0.0f, b = 0.0f;
            switch (colorAt(col, row)) {
            case CfaColor::Red:
                r = center;
                b = g + diagDiff(col, row);
                break;
            case CfaColor::Blue:
                b = center;
                r = g + diagDiff(col, row);
                break;
            case CfaColor::Green:
                if ((row & 1) == 0) {
                    b = g + axisDiff(col, row, 1, 0);
                    r = g + axisDiff(col, row, 0, 1);
                } else {
                    r = g + axisDiff(col, row, 1, 0);
                    b = g + axisDiff(col, row, 0, 1);
                }
                break;
            }
            rectifiedRgb[rectIdx * 3 + 0] = std::max(r, 0.0f);
            rectifiedRgb[rectIdx * 3 + 1] = std::max(g, 0.0f);
            rectifiedRgb[rectIdx * 3 + 2] = std::max(b, 0.0f);
            rectifiedMask[rectIdx] = 1;
        }
    });

    constexpr float kGapFloor = 1.0f / 65535.0f;
    superccd::parallel::forRows(rectHeight, 8, [&](int y, unsigned) {
        for (int x = 0; x < rectWidth; ++x) {
            const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(rectWidth) + static_cast<size_t>(x);
            if (rectifiedMask[idx]) continue;
            const bool haveL = x > 0 && rectifiedMask[idx - 1];
            const bool haveR = x + 1 < rectWidth && rectifiedMask[idx + 1];
            const bool haveU = y > 0 && rectifiedMask[idx - static_cast<size_t>(rectWidth)];
            const bool haveD = y + 1 < rectHeight && rectifiedMask[idx + static_cast<size_t>(rectWidth)];
            const bool haveH = haveL && haveR;
            const bool haveV = haveU && haveD;
            if (haveH && haveV) {
                const float gH = std::abs(rectifiedRgb[(idx - 1) * 3 + 1] - rectifiedRgb[(idx + 1) * 3 + 1]);
                const float gV = std::abs(rectifiedRgb[(idx - static_cast<size_t>(rectWidth)) * 3 + 1] -
                                          rectifiedRgb[(idx + static_cast<size_t>(rectWidth)) * 3 + 1]);
                const float wH = 1.0f / (kGapFloor + gH);
                const float wV = 1.0f / (kGapFloor + gV);
                const float invSum = 1.0f / (wH + wV);
                for (int c = 0; c < 3; ++c) {
                    const float h = 0.5f * (rectifiedRgb[(idx - 1) * 3 + c] + rectifiedRgb[(idx + 1) * 3 + c]);
                    const float v = 0.5f * (rectifiedRgb[(idx - static_cast<size_t>(rectWidth)) * 3 + c] +
                                            rectifiedRgb[(idx + static_cast<size_t>(rectWidth)) * 3 + c]);
                    rectifiedRgb[idx * 3 + c] = (h * wH + v * wV) * invSum;
                }
            } else if (haveH || haveV) {
                for (int c = 0; c < 3; ++c) {
                    rectifiedRgb[idx * 3 + c] = haveH
                        ? 0.5f * (rectifiedRgb[(idx - 1) * 3 + c] + rectifiedRgb[(idx + 1) * 3 + c])
                        : 0.5f * (rectifiedRgb[(idx - static_cast<size_t>(rectWidth)) * 3 + c] +
                                  rectifiedRgb[(idx + static_cast<size_t>(rectWidth)) * 3 + c]);
                }
            } else {
                float sums[3] = {0.0f, 0.0f, 0.0f};
                int cnt = 0;
                const auto addN = [&](size_t nIdx) {
                    for (int c = 0; c < 3; ++c) sums[c] += rectifiedRgb[nIdx * 3 + c];
                    ++cnt;
                };
                if (haveL) addN(idx - 1);
                if (haveR) addN(idx + 1);
                if (haveU) addN(idx - static_cast<size_t>(rectWidth));
                if (haveD) addN(idx + static_cast<size_t>(rectWidth));
                if (cnt > 0) {
                    for (int c = 0; c < 3; ++c) rectifiedRgb[idx * 3 + c] = sums[c] / static_cast<float>(cnt);
                }
            }
        }
    });

    rectWidthOut = rectWidth;
    rectHeightOut = rectHeight;
    return true;
}

bool rectifyDemosaicedRgb(const std::vector<uint16_t> &rgb,
                          int width,
                          int height,
                          const SuperCCDMetadata &metadata,
                          float codeScale,
                          superccd::SceneImage &scene,
                          std::string &error)
{
    if (width <= 0 || height <= 0 ||
        rgb.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 3) {
        error = "Invalid demosaiced RGB data.";
        return false;
    }

    const int fujiWidth = metadata.fujiWidth > 0 ? metadata.fujiWidth : width / 2;
    const int rectWidth = fujiWidth * 2 + 1;
    const int rectHeight = (height - fujiWidth) * 2 + 1;
    if (rectWidth <= 0 || rectHeight <= 0) {
        error = "Invalid Fuji sensor geometry.";
        return false;
    }

    auto rowBounds = [&](int row) {
        const int start = std::abs(fujiWidth - row);
        const int end = std::min({width, rectHeight + fujiWidth - row, rectWidth - fujiWidth + row});
        return std::pair<int, int>(start, end);
    };

    // Map the 45-degree SuperCCD diamond onto the full 1:1 upright honeycomb grid
    // (~4256x2848 / 12.1 MP on S3/S5 Pro), preserving the full sqrt(2)x horizontal
    // and vertical sampling density of the octagonal honeycomb lattice.
    int minX = std::numeric_limits<int>::max();
    int minY = std::numeric_limits<int>::max();
    int maxX = std::numeric_limits<int>::lowest();
    int maxY = std::numeric_limits<int>::lowest();

    for (int row = 0; row < height; ++row) {
        const auto [start, end] = rowBounds(row);
        if (start >= end) continue;
        const int endpoints[2] = {start, end - 1};
        for (int col : endpoints) {
            const int diagX = fujiWidth - row + col;
            const int diagY = row + col - fujiWidth;
            minX = std::min(minX, diagX);
            minY = std::min(minY, diagY);
            maxX = std::max(maxX, diagX);
            maxY = std::max(maxY, diagY);
        }
    }
    if (minX > maxX || minY > maxY) {
        error = "Invalid Fuji sensor geometry.";
        return false;
    }

    // Trim 1 pixel inside the extreme diamond tips so every output edge is solidly populated.
    if (maxX - minX >= 4) { ++minX; --maxX; }
    if (maxY - minY >= 4) { ++minY; --maxY; }

    const int outWidth = maxX - minX + 1;
    const int outHeight = maxY - minY + 1;
    const size_t outPixelCount = static_cast<size_t>(outWidth) * static_cast<size_t>(outHeight);

    auto isInsideDiamond = [&](int c, int r) {
        if (r < 0 || r >= height || c < 0 || c >= width) return false;
        const auto [start, end] = rowBounds(r);
        return c >= start && c < end;
    };

    auto floorDiv2 = [](int v) -> int {
        return v >= 0 ? (v / 2) : ((v - 1) / 2);
    };

    scene.width = outWidth;
    scene.height = outHeight;
    scene.rgb.assign(outPixelCount * 3, 0.0f);

    // Fixed Catmull-Rom bicubic weights at exact half-pixel offset (0.5):
    // [-1/16, 9/16, 9/16, -1/16].
    constexpr float kCatmull[4] = {-0.0625f, 0.5625f, 0.5625f, -0.0625f};

    superccd::parallel::forRows(outHeight, 8, [&](int oy, unsigned) {
        const int diagY = oy + minY;
        float *dstRow = scene.rgb.data() + static_cast<size_t>(oy) * static_cast<size_t>(outWidth) * 3;
        for (int ox = 0; ox < outWidth; ++ox) {
            const int diagX = ox + minX;
            float *out = dstRow + static_cast<size_t>(ox) * 3;

            const int sumXY = diagX + diagY;
            const int diffYX = diagY - diagX;

            if ((sumXY & 1) == 0) {
                // Exact photosite position: copy AMaZE RGB directly with zero interpolation blur.
                const int col = sumXY / 2;
                const int row = fujiWidth + (diffYX / 2);
                if (isInsideDiamond(col, row)) {
                    const uint16_t *p = rgb.data() +
                        (static_cast<size_t>(row) * static_cast<size_t>(width) + static_cast<size_t>(col)) * 3;
                    out[0] = p[0] * codeScale;
                    out[1] = p[1] * codeScale;
                    out[2] = p[2] * codeScale;
                } else {
                    // Nearest valid neighbor fallback on extreme diamond boundary
                    const int cc = std::clamp(col, 0, width - 1);
                    const int rr = std::clamp(row, 0, height - 1);
                    const uint16_t *p = rgb.data() +
                        (static_cast<size_t>(rr) * static_cast<size_t>(width) + static_cast<size_t>(cc)) * 3;
                    out[0] = p[0] * codeScale;
                    out[1] = p[1] * codeScale;
                    out[2] = p[2] * codeScale;
                }
                continue;
            }

            // Honeycomb gap position: exact half-pixel center (c0 + 0.5, r0 + 0.5).
            const int c0 = floorDiv2(sumXY);
            const int r0 = fujiWidth + floorDiv2(diffYX);

            // Fast interior path: diamond is convex, so checking the 4 corners of the 4x4
            // stencil guarantees all 16 samples lie inside the valid sensor diamond.
            if (isInsideDiamond(c0 - 1, r0 - 1) && isInsideDiamond(c0 + 2, r0 - 1) &&
                isInsideDiamond(c0 - 1, r0 + 2) && isInsideDiamond(c0 + 2, r0 + 2)) {
                float rSum = 0.0f, gSum = 0.0f, bSum = 0.0f;
                for (int dy = 0; dy < 4; ++dy) {
                    const float wy = kCatmull[dy];
                    const uint16_t *rowPtr = rgb.data() +
                        (static_cast<size_t>(r0 - 1 + dy) * static_cast<size_t>(width) +
                         static_cast<size_t>(c0 - 1)) * 3;
                    const float rx = kCatmull[0] * rowPtr[0] + kCatmull[1] * rowPtr[3] +
                                     kCatmull[2] * rowPtr[6] + kCatmull[3] * rowPtr[9];
                    const float gx = kCatmull[0] * rowPtr[1] + kCatmull[1] * rowPtr[4] +
                                     kCatmull[2] * rowPtr[7] + kCatmull[3] * rowPtr[10];
                    const float bx = kCatmull[0] * rowPtr[2] + kCatmull[1] * rowPtr[5] +
                                     kCatmull[2] * rowPtr[8] + kCatmull[3] * rowPtr[11];
                    rSum += wy * rx;
                    gSum += wy * gx;
                    bSum += wy * bx;
                }
                out[0] = std::max(rSum, 0.0f) * codeScale;
                out[1] = std::max(gSum, 0.0f) * codeScale;
                out[2] = std::max(bSum, 0.0f) * codeScale;
            } else {
                // Border fallback: average valid samples in the immediate 2x2 diamond cell.
                float rSum = 0.0f, gSum = 0.0f, bSum = 0.0f;
                int count = 0;
                for (int dy = 0; dy <= 1; ++dy) {
                    const int rr = r0 + dy;
                    for (int dx = 0; dx <= 1; ++dx) {
                        const int cc = c0 + dx;
                        if (isInsideDiamond(cc, rr)) {
                            const uint16_t *p = rgb.data() +
                                (static_cast<size_t>(rr) * static_cast<size_t>(width) + static_cast<size_t>(cc)) * 3;
                            rSum += p[0];
                            gSum += p[1];
                            bSum += p[2];
                            ++count;
                        }
                    }
                }
                if (count > 0) {
                    const float inv = codeScale / static_cast<float>(count);
                    out[0] = rSum * inv;
                    out[1] = gSum * inv;
                    out[2] = bSum * inv;
                } else {
                    out[0] = out[1] = out[2] = 0.0f;
                }
            }
        }
    });
    return true;
}

bool readSelectedShotCfa(const std::string &inputPath,
                         int shotSelect,
                         std::vector<uint16_t> &cfaData,
                         int &width,
                         int &height,
                         int &bitDepth,
                         SuperCCDMetadata &metadata,
                         std::vector<uint8_t> &channelMap,
                         std::string &error)
{
    auto rawStorage = std::make_unique<LibRaw>();
    LibRaw &raw = *rawStorage;
    raw.imgdata.rawparams.shot_select = static_cast<unsigned>(shotSelect);

    int result = raw.open_file(inputPath.c_str());
    if (result != LIBRAW_SUCCESS) {
        error = libraw_strerror(result);
        return false;
    }

    const int detectedFujiWidth =
        raw.get_internal_data_pointer()->internal_output_params.fuji_width;
    if (raw.imgdata.idata.raw_count < 2 || detectedFujiWidth <= 0) {
        std::string cam = raw.imgdata.idata.model;
        if (cam.empty()) cam = "unknown camera";
        error = "Unsupported RAF format (" + cam +
                "): only dual-shot Fujifilm Super CCD SR files (FinePix S3 Pro / S5 Pro) are supported.";
        return false;
    }

    metadata.make = raw.imgdata.idata.make;
    metadata.model = raw.imgdata.idata.model;
    metadata.software = raw.imgdata.idata.software;
    metadata.lensModel = raw.imgdata.lens.Lens;
    metadata.iso = raw.imgdata.other.iso_speed;
    metadata.aperture = raw.imgdata.other.aperture;
    metadata.shutter = raw.imgdata.other.shutter;
    metadata.focalLength = raw.imgdata.other.focal_len;
    metadata.fujiWidth = detectedFujiWidth;
    metadata.flip = raw.imgdata.sizes.flip;
    metadata.hasFlip = (metadata.flip != 0);
    metadata.dateTime.clear();
    if (raw.imgdata.other.timestamp > 0) {
        char dateBuf[32];
        struct tm localTime {};
#ifdef _WIN32
        localtime_s(&localTime, &raw.imgdata.other.timestamp);
#else
        localtime_r(&raw.imgdata.other.timestamp, &localTime);
#endif
        std::strftime(dateBuf, sizeof(dateBuf), "%Y:%m:%d %H:%M:%S", &localTime);
        metadata.dateTime = dateBuf;
    }

    result = raw.unpack();
    if (result != LIBRAW_SUCCESS) {
        error = libraw_strerror(result);
        return false;
    }
    if (!raw.imgdata.rawdata.raw_image) {
        error = "Unable to access native raw image buffer.";
        return false;
    }

    metadata.whiteLevel = static_cast<uint16_t>(std::min<unsigned>(raw.imgdata.color.maximum, 65535u));

    const auto &color = raw.imgdata.color;
    const auto &dngLevels = raw.imgdata.color.dng_levels;
    const double blackR = dngLevels.dng_black ? static_cast<double>(dngLevels.dng_black)
                                              : static_cast<double>(color.cblack[0] ? color.cblack[0] : color.black);
    const double blackG2 = dngLevels.dng_black ? static_cast<double>(dngLevels.dng_black)
                                               : static_cast<double>(color.cblack[1] ? color.cblack[1] : color.black);
    const double blackB = dngLevels.dng_black ? static_cast<double>(dngLevels.dng_black)
                                              : static_cast<double>(color.cblack[2] ? color.cblack[2] : color.black);
    const double blackG1 = dngLevels.dng_black ? static_cast<double>(dngLevels.dng_black)
                                               : static_cast<double>(color.cblack[3] ? color.cblack[3] : color.black);
    metadata.blackLevels = {blackG1, blackB, blackR, blackG2};
    metadata.hasBlackLevels = (blackG1 > 0.0 || blackB > 0.0 || blackR > 0.0 || blackG2 > 0.0);

    if (color.cam_mul[0] > 0.0f && color.cam_mul[1] > 0.0f && color.cam_mul[2] > 0.0f) {
        const double neutralR = 1.0 / static_cast<double>(color.cam_mul[0]);
        const double neutralG1 = 1.0 / static_cast<double>(color.cam_mul[1]);
        const double neutralB = 1.0 / static_cast<double>(color.cam_mul[2]);
        const double g2Mul = color.cam_mul[3] > 0.0f ? color.cam_mul[3] : color.cam_mul[1];
        const double neutralG2 = 1.0 / static_cast<double>(g2Mul);
        const double neutralG = 0.5 * (neutralG1 + neutralG2);
        if (neutralG > 0.0) {
            const double scale = 1.0 / neutralG;
            metadata.asShotNeutral = {neutralR * scale, 1.0, neutralB * scale};
            metadata.hasAsShotNeutral = true;
            metadata.asShotTint = (neutralG2 > 0.0) ? ((neutralG1 - neutralG2) / neutralG2) * 100.0 : 0.0;
        }
    }

    bool hasColorMatrix = false;
    std::array<double, 9> cm = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    if (color.dng_color[0].parsedfields != 0) {
        for (int xyz = 0; xyz < 3; ++xyz) {
            cm[xyz + 0] = static_cast<double>(color.dng_color[0].colormatrix[0][xyz]);
            cm[xyz + 3] = 0.5 * (static_cast<double>(color.dng_color[0].colormatrix[1][xyz]) +
                                 static_cast<double>(color.dng_color[0].colormatrix[3][xyz]));
            cm[xyz + 6] = static_cast<double>(color.dng_color[0].colormatrix[2][xyz]);
        }
        hasColorMatrix = true;
    } else {
        bool any = false;
        for (int r = 0; r < 4 && !any; ++r) {
            for (int c = 0; c < 3; ++c) {
                if (std::abs(static_cast<double>(color.cam_xyz[r][c])) > 1e-6) {
                    any = true;
                    break;
                }
            }
        }
        if (any) {
            for (int xyz = 0; xyz < 3; ++xyz) {
                cm[xyz + 0] = static_cast<double>(color.cam_xyz[0][xyz]);
                cm[xyz + 3] = 0.5 * (static_cast<double>(color.cam_xyz[1][xyz]) +
                                     static_cast<double>(color.cam_xyz[3][xyz]));
                cm[xyz + 6] = static_cast<double>(color.cam_xyz[2][xyz]);
            }
            hasColorMatrix = true;
        }
    }
    metadata.colorMatrix1 = cm;
    metadata.hasColorMatrix1 = hasColorMatrix;

    result = raw.raw2image();
    if (result != LIBRAW_SUCCESS) {
        error = libraw_strerror(result);
        return false;
    }
    if (!raw.imgdata.image) {
        error = "Unable to access Fuji-rotated image buffer.";
        return false;
    }

    bitDepth = 16;
    width = raw.imgdata.sizes.iwidth;
    height = raw.imgdata.sizes.iheight;
    if (width <= 0 || height <= 0) {
        error = "Invalid rotated image dimensions for selected shot.";
        return false;
    }

    const size_t pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
    cfaData.resize(pixelCount);
    channelMap.assign(pixelCount, 0xFF);
    for (size_t i = 0; i < pixelCount; ++i) {
        uint16_t value = 0;
        uint8_t ch = 0xFF;
        for (int c = 0; c < 4; ++c) {
            const uint16_t sample = raw.imgdata.image[i][c];
            if (sample != 0) {
                value = sample;
                ch = static_cast<uint8_t>(c);
                break;
            }
        }
        cfaData[i] = value;
        channelMap[i] = ch;
    }
    return true;
}

bool sameBaseScene(const ConversionSettings &a, const ConversionSettings &b)
{
    const auto normExport = [](ExportMode m) {
        return m == ExportMode::NativeSuperCcdDng ? ExportMode::RawCfa6MP : m;
    };
    if (normExport(a.exportMode) != normExport(b.exportMode) ||
        a.previewMethod != b.previewMethod ||
        a.rHeadroomScale != b.rHeadroomScale ||
        a.srChannelMode != b.srChannelMode) {
        return false;
    }
    if (a.srChannelMode == superccd::SrChannelMode::SOnly) {
        return a.sExposureEv == b.sExposureEv &&
               a.sRedGain == b.sRedGain &&
               a.sBlueGain == b.sBlueGain;
    }
    if (a.srChannelMode == superccd::SrChannelMode::ROnly) {
        return a.rExposureEv == b.rExposureEv &&
               a.rRedGain == b.rRedGain &&
               a.rBlueGain == b.rBlueGain &&
               a.rLumaNoiseReduction == b.rLumaNoiseReduction;
    }
    return a.srBlendFormula == b.srBlendFormula &&
           a.rTransitionStart == b.rTransitionStart &&
           a.rTransitionDelay == b.rTransitionDelay &&
           a.rTransitionSmoothness == b.rTransitionSmoothness &&
           a.rMixStrength == b.rMixStrength &&
           a.s7Mix == b.s7Mix &&
           a.s7Gamma == b.s7Gamma &&
           a.s7Power == b.s7Power &&
           a.sExposureEv == b.sExposureEv &&
           a.sRedGain == b.sRedGain &&
           a.sBlueGain == b.sBlueGain &&
           a.rExposureEv == b.rExposureEv &&
           a.rRedGain == b.rRedGain &&
           a.rBlueGain == b.rBlueGain &&
           a.rLumaNoiseReduction == b.rLumaNoiseReduction;
}

bool sameFinalScene(const ConversionSettings &a, const ConversionSettings &b)
{
    return sameBaseScene(a, b) &&
           a.correctPreviewOutliers == b.correctPreviewOutliers &&
           a.lumaNoiseReduction == b.lumaNoiseReduction &&
           a.chromaNoiseReduction == b.chromaNoiseReduction &&
           a.previewRotation == b.previewRotation;
}

struct MipSampleInfo {
    const float *pixels = nullptr;
    int width = 0;
    int height = 0;
    double levelScale = 1.0;
};

MipSampleInfo selectMip(const superccd::SceneImage &scene, double stepX, double stepY)
{
    MipSampleInfo info;
    info.pixels = scene.rgb.data();
    info.width = scene.width;
    info.height = scene.height;
    info.levelScale = 1.0;
    const double step = std::min(stepX, stepY);
    for (const superccd::SceneMip &mip : scene.mips) {
        if (info.levelScale * 2.0 > step) break;
        info.pixels = mip.rgb.data();
        info.width = mip.width;
        info.height = mip.height;
        info.levelScale *= 2.0;
    }
    return info;
}

} // namespace

int SuperCCDEngine::readFileRotationDegrees(const std::string &inputPath)
{
    auto raw = std::make_unique<LibRaw>();
    if (raw->open_file(inputPath.c_str()) != LIBRAW_SUCCESS) {
        return 0;
    }
    const int flip = raw->imgdata.sizes.flip;
    if (flip == 6) return 90;
    if (flip == 3) return 180;
    if (flip == 5) return 270;
    return 0;
}

bool SuperCCDEngine::ensureCfaCache(const std::string &inputPath, std::string &error)
{
    std::int64_t mtime = 0;
    std::uint64_t fsize = 0;
    if (!statFile(inputPath, mtime, fsize)) {
        error = "Input file does not exist.";
        return false;
    }
    if (m_cfaCache.valid &&
        m_cfaCache.inputPath == inputPath &&
        m_cfaCache.fileMtime == mtime &&
        m_cfaCache.fileSize == fsize) {
        return true;
    }

    CfaCache rebuilt;
    rebuilt.inputPath = inputPath;
    rebuilt.fileMtime = mtime;
    rebuilt.fileSize = fsize;

    std::vector<uint8_t> sChannels;
    std::vector<uint8_t> rChannels;
    int rWidth = 0, rHeight = 0, rBitDepth = 0;
    SuperCCDMetadata rMetadata;
    std::string sError, rError;

    std::future<bool> sRead = std::async(std::launch::async, [&]() {
        return readSelectedShotCfa(inputPath, 0, rebuilt.sCfa,
                                   rebuilt.width, rebuilt.height, rebuilt.bitDepth,
                                   rebuilt.metadata, sChannels, sError);
    });
    const bool rOk = readSelectedShotCfa(inputPath, 1, rebuilt.rCfa,
                                         rWidth, rHeight, rBitDepth,
                                         rMetadata, rChannels, rError);
    const bool sOk = sRead.get();
    if (!sOk) {
        error = sError;
        return false;
    }
    if (!rOk) {
        error = rError;
        return false;
    }

    std::vector<uint16_t> alignedRCfa;
    std::vector<uint8_t> canonicalChannels;
    superccd::CfaPlaneAlignmentInfo alignInfo;
    std::string alignError;
    if (!superccd::alignSecondaryCfaToPrimary(
            rebuilt.sCfa, sChannels, rebuilt.width, rebuilt.height, rebuilt.metadata.fujiWidth,
            rebuilt.rCfa, rChannels, rWidth, rHeight, rMetadata.fujiWidth,
            alignedRCfa, canonicalChannels, alignInfo, alignError)) {
        error = "Unable to align S and R canvases: " + alignError;
        return false;
    }

    rebuilt.rCfa = std::move(alignedRCfa);
    rebuilt.channels = std::move(canonicalChannels);
    rebuilt.nominalWhite = std::max<double>(rebuilt.metadata.whiteLevel, 1.0);

    superccd::projectRToSSites(rebuilt.rCfa, rebuilt.channels,
                               rebuilt.width, rebuilt.height, rebuilt.projectedR);
    rebuilt.calibration = superccd::calibrateSr(
        rebuilt.sCfa, rebuilt.projectedR, rebuilt.channels,
        rebuilt.width, rebuilt.height, rebuilt.nominalWhite, rebuilt.metadata.iso);

    rebuilt.valid = true;
    m_cfaCache = std::move(rebuilt);
    return true;
}

superccd::SrMergeStats SuperCCDEngine::mergeCached(const ConversionSettings &settings,
                                                   std::vector<float> &merged)
{
    CfaCache &cache = m_cfaCache;
    superccd::SrMergeParams params;
    params.channelMode = settings.srChannelMode;
    params.blendFormula = settings.srBlendFormula;
    params.start = settings.rTransitionStart;
    params.width = settings.rTransitionDelay;
    params.smoothness = settings.rTransitionSmoothness;
    params.rMixStrength = settings.rMixStrength;
    params.s7Mix = settings.s7Mix;
    params.s7Gamma = settings.s7Gamma;
    params.s7Power = settings.s7Power;
    params.sExposureEv = settings.sExposureEv;
    params.sRedGain = settings.sRedGain;
    params.sBlueGain = settings.sBlueGain;
    params.rExposureEv = settings.rExposureEv;
    params.rRedGain = settings.rRedGain;
    params.rBlueGain = settings.rBlueGain;

    std::vector<float> denoisedR;
    const std::vector<float> *rSource = &cache.projectedR;
    if (settings.rLumaNoiseReduction > 0.0 &&
        settings.srChannelMode != superccd::SrChannelMode::SOnly) {
        denoisedR = cache.projectedR;
        superccd::denoiseProjectedR(denoisedR, cache.sCfa, cache.channels,
                                    cache.width, cache.height, cache.calibration,
                                    params, cache.metadata.iso, settings.rLumaNoiseReduction);
        rSource = &denoisedR;
    }

    return superccd::mergeSr(cache.sCfa, *rSource, cache.channels,
                             cache.width, cache.height, cache.calibration,
                             params, cache.nominalWhite, merged);
}

bool SuperCCDEngine::process(const std::string &inputPath,
                             const std::string &outputPath,
                             const ConversionSettings &settings,
                             std::string &error)
{
    if (!ensureCfaCache(inputPath, error)) {
        return false;
    }

    std::vector<float> mergedLinear;
    const superccd::SrMergeStats mergeStats = mergeCached(settings, mergedLinear);
    const double outputRange = std::max(mergeStats.maxValue, 1.0);
    std::vector<uint16_t> mergedSr;
    quantizeMerged(mergedLinear, outputRange, mergedSr);
    mergedLinear = std::vector<float>();

    const bool nativeMode = (settings.exportMode == ExportMode::NativeSuperCcdDng);
    const int fujiWidth = m_cfaCache.metadata.fujiWidth > 0
        ? m_cfaCache.metadata.fujiWidth : m_cfaCache.width / 2;

    auto writeOneCfaDng = [&](const std::string &path,
                              const std::vector<uint16_t> &canvas,
                              double baselineEv,
                              uint16_t whiteLevel,
                              bool preserveBlack) -> bool {
        SuperCCDMetadata meta = m_cfaCache.metadata;
        meta.whiteLevel = whiteLevel;
        meta.baselineExposure = baselineEv;
        meta.hasBaselineExposure = true;
        if (!preserveBlack) {
            meta.blackLevels = {0.0, 0.0, 0.0, 0.0};
            meta.hasBlackLevels = false;
        }
        if (nativeMode) {
            std::vector<uint16_t> nativeCfa;
            superccd::NativeSuperCcdGeometry geom;
            std::string packErr;
            if (!superccd::packDiamondCfaToNativeSuperCcd(
                    canvas, m_cfaCache.width, m_cfaCache.height, fujiWidth,
                    nativeCfa, geom, packErr)) {
                error = packErr;
                return false;
            }
            return DngWriter::writeNativeSuperCcdDng(
                path, nativeCfa, geom.dngWidth, geom.dngHeight, 16, meta, error);
        }
        return DngWriter::writeDng(
            path, canvas, m_cfaCache.width, m_cfaCache.height, 16, meta, error);
    };

    if (!writeOneCfaDng(outputPath, mergedSr, std::log2(outputRange), 65535, false)) {
        return false;
    }

    if (settings.exportPlaneImages) {
        const std::filesystem::path outP(outputPath);
        const std::string stem = outP.stem().string();
        const std::string ext = outP.extension().string();
        const std::filesystem::path parent = outP.parent_path();

        const std::string sPath = (parent / (stem + "_S" + ext)).string();
        const std::string rPath = (parent / (stem + "_R" + ext)).string();

        if (!writeOneCfaDng(sPath, m_cfaCache.sCfa, 0.0, m_cfaCache.metadata.whiteLevel, true)) {
            return false;
        }
        if (!writeOneCfaDng(rPath, m_cfaCache.rCfa, 0.0, m_cfaCache.metadata.whiteLevel, true)) {
            return false;
        }
    }

    return true;
}

bool SuperCCDEngine::renderBaseScene(const std::string &inputPath,
                                     const ConversionSettings &settings,
                                     std::shared_ptr<superccd::SceneImage> &sceneOut,
                                     std::string &error)
{
    if (!ensureCfaCache(inputPath, error)) {
        return false;
    }
    const CfaCache &cache = m_cfaCache;
    const SuperCCDMetadata &metadata = cache.metadata;

    std::vector<float> merged;
    const superccd::SrMergeStats mergeStats = mergeCached(settings, merged);

    auto scene = std::make_shared<superccd::SceneImage>();
    scene->iso = metadata.iso > 0 ? metadata.iso : 100.0;
    scene->headroomEv = std::log2(std::max(mergeStats.maxValue, 1.0));
    scene->hasColorMatrix = metadata.hasColorMatrix1;
    scene->xyzToCam = metadata.colorMatrix1;
    if (metadata.hasAsShotNeutral) {
        for (size_t c = 0; c < 3; ++c) {
            scene->asShotMul[c] = metadata.asShotNeutral[1] / metadata.asShotNeutral[c];
        }
    }

    superccd::SrMergeParams mergeParams;
    mergeParams.channelMode = settings.srChannelMode;
    mergeParams.blendFormula = settings.srBlendFormula;
    mergeParams.start = settings.rTransitionStart;
    mergeParams.width = settings.rTransitionDelay;
    mergeParams.smoothness = settings.rTransitionSmoothness;
    mergeParams.rMixStrength = settings.rMixStrength;
    mergeParams.s7Mix = settings.s7Mix;
    mergeParams.s7Gamma = settings.s7Gamma;
    mergeParams.s7Power = settings.s7Power;
    mergeParams.sExposureEv = settings.sExposureEv;
    mergeParams.sRedGain = settings.sRedGain;
    mergeParams.sBlueGain = settings.sBlueGain;
    mergeParams.rExposureEv = settings.rExposureEv;
    mergeParams.rRedGain = settings.rRedGain;
    mergeParams.rBlueGain = settings.rBlueGain;

    const double white = cache.nominalWhite;
    const double isoScale = scene->iso / 100.0;
    const double gain = cache.calibration.gain[1] * superccd::srEffectiveRScale(1, mergeParams);
    scene->noise.sRead = static_cast<float>(9.0 * std::pow(isoScale, 0.55) / white);
    scene->noise.sShot = static_cast<float>(0.9 * isoScale / white);
    scene->noise.rRead = static_cast<float>(0.75 * gain * 7.0 * std::pow(isoScale, 0.7) / white);
    scene->noise.rShot = static_cast<float>(0.56 * gain * 2.0 * isoScale / white);
    scene->noise.rStart = settings.srChannelMode == superccd::SrChannelMode::ROnly
        ? 0.0f
        : static_cast<float>(settings.rTransitionStart * cache.calibration.sClip[1] / white);

    if (settings.previewMethod == PreviewMethod::AmazeDebayer) {
        const double outputRange = std::max(mergeStats.maxValue, 1.0);
        std::vector<uint16_t> merged16;
        quantizeMerged(merged, outputRange, merged16);
        merged = std::vector<float>();

        SuperCCDMetadata amazeMetadata = metadata;
        amazeMetadata.whiteLevel = 65535;
        std::vector<uint16_t> demosaiced;
        int demW = 0, demH = 0;
        if (!demosaicSparseBayerAmaze(merged16, cache.width, cache.height, amazeMetadata,
                                      demosaiced, demW, demH, error)) {
            return false;
        }
        if (!rectifyDemosaicedRgb(demosaiced, demW, demH, metadata,
                                  static_cast<float>(outputRange / 65535.0), *scene, error)) {
            return false;
        }
    } else {
        int rectW = 0, rectH = 0;
        if (!demosaicToRectified(merged, cache.width, cache.height, metadata, white,
                                 scene->asShotMul, scene->rgb, rectW, rectH, error)) {
            return false;
        }
        merged = std::vector<float>();
        scene->width = rectW;
        scene->height = rectH;
        suppressFalseColor(scene->rgb, rectW, rectH);

        const float inverse[3] = {
            static_cast<float>(1.0 / scene->asShotMul[0]),
            static_cast<float>(1.0 / scene->asShotMul[1]),
            static_cast<float>(1.0 / scene->asShotMul[2])};
        superccd::parallel::forRows(rectH, 16, [&](int y, unsigned) {
            float *row = scene->rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(rectW) * 3;
            for (int x = 0; x < rectW; ++x) {
                row[x * 3 + 0] *= inverse[0];
                row[x * 3 + 1] *= inverse[1];
                row[x * 3 + 2] *= inverse[2];
            }
        });
    }

    const double rWeightAtClip = superccd::srBlendWeight(1.0, mergeParams);
    for (size_t color = 0; color < 3; ++color) {
        const double sScale = superccd::srEffectiveSScale(static_cast<int>(color), mergeParams);
        const double sCeil = (cache.calibration.sClip[color] * sScale) / white;
        const double rScale = superccd::srEffectiveRScale(static_cast<int>(color), mergeParams);
        const double rCeil = (cache.calibration.rClip[color] * cache.calibration.gain[color] +
                              cache.calibration.intercept[color]) * rScale / white;
        if (settings.srChannelMode == superccd::SrChannelMode::SOnly) {
            scene->channelCeiling[color] = static_cast<float>(sCeil);
        } else if (settings.srChannelMode == superccd::SrChannelMode::ROnly) {
            scene->channelCeiling[color] = static_cast<float>(rCeil);
        } else {
            scene->channelCeiling[color] = static_cast<float>(sCeil + (rCeil - sCeil) * rWeightAtClip);
        }
        scene->recordedCeiling[color] = scene->channelCeiling[color];
    }

    sceneOut = std::move(scene);
    return true;
}

bool SuperCCDEngine::renderScene(const std::string &inputPath,
                                 const ConversionSettings &settings,
                                 superccd::SceneImagePtr &sceneOut,
                                 std::string &error)
{
    std::int64_t mtime = 0;
    std::uint64_t fsize = 0;
    if (!statFile(inputPath, mtime, fsize)) {
        error = "Input file does not exist.";
        return false;
    }

    const size_t slot =
        settings.srChannelMode == superccd::SrChannelMode::SOnly ? 1 :
        (settings.srChannelMode == superccd::SrChannelMode::ROnly ? 2 : 0);

    SceneCacheSlot &finalCache = m_finalScenes[slot];
    if (finalCache.scene && finalCache.path == inputPath &&
        finalCache.fileMtime == mtime && finalCache.fileSize == fsize &&
        sameFinalScene(finalCache.settings, settings)) {
        sceneOut = finalCache.scene;
        return true;
    }

    SceneCacheSlot &baseCache = m_baseScenes[slot];
    const bool haveBase = baseCache.scene && baseCache.path == inputPath &&
                          baseCache.fileMtime == mtime && baseCache.fileSize == fsize &&
                          sameBaseScene(baseCache.settings, settings);
    if (!haveBase) {
        baseCache = SceneCacheSlot();
        std::shared_ptr<superccd::SceneImage> base;
        if (!renderBaseScene(inputPath, settings, base, error)) {
            return false;
        }
        baseCache.path = inputPath;
        baseCache.fileMtime = mtime;
        baseCache.fileSize = fsize;
        baseCache.settings = settings;
        baseCache.scene = std::move(base);
    }

    auto scene = std::make_shared<superccd::SceneImage>(*baseCache.scene);
    if (settings.correctPreviewOutliers) {
        PreviewPixelCorrection::suppressIsolatedLumaOutliers(scene->rgb, scene->width, scene->height);
    }
    superccd::reduceSceneNoise(*scene, settings.lumaNoiseReduction, settings.chromaNoiseReduction, nullptr);
    superccd::rotateScene(*scene, settings.previewRotation);
    superccd::finalizeScene(*scene);

    finalCache.path = inputPath;
    finalCache.fileMtime = mtime;
    finalCache.fileSize = fsize;
    finalCache.settings = settings;
    finalCache.scene = scene;
    sceneOut = std::move(scene);
    return true;
}

bool SuperCCDEngine::recommendAutoBlend(const std::string &inputPath,
                                        superccd::AutoBlendRecommendation &recommendationOut,
                                        std::string &error)
{
    if (!ensureCfaCache(inputPath, error)) {
        return false;
    }
    recommendationOut = superccd::recommendAutoBlend(
        m_cfaCache.sCfa,
        m_cfaCache.projectedR,
        m_cfaCache.channels,
        m_cfaCache.width,
        m_cfaCache.height,
        m_cfaCache.calibration,
        m_cfaCache.metadata.iso);
    return true;
}

superccd::EditParams SuperCCDEngine::composeEditParams(const superccd::EditParams &channel,
                                                       const superccd::EditParams &master)
{
    superccd::EditParams out;
    out.exposureEv = std::clamp(channel.exposureEv + master.exposureEv, -5.0, 5.0);
    out.kelvin = channel.kelvin > 0.0 ? channel.kelvin : master.kelvin;
    out.tint = std::clamp(channel.tint + master.tint, -100.0, 100.0);
    out.contrast = std::clamp(channel.contrast + master.contrast, -100.0, 100.0);
    out.highlights = std::clamp(channel.highlights + master.highlights, -100.0, 100.0);
    out.shadows = std::clamp(channel.shadows + master.shadows, -100.0, 100.0);
    out.whites = std::clamp(channel.whites + master.whites, -100.0, 100.0);
    out.blacks = std::clamp(channel.blacks + master.blacks, -100.0, 100.0);
    out.gamma = std::clamp(channel.gamma * master.gamma, 0.3, 3.0);
    out.vibrance = std::clamp(channel.vibrance + master.vibrance, -100.0, 100.0);
    out.saturation = std::clamp(channel.saturation + master.saturation, -100.0, 100.0);
    out.sharpenAmount = std::clamp(channel.sharpenAmount + master.sharpenAmount, 0.0, 100.0);
    out.reconstructHighlights = channel.reconstructHighlights && master.reconstructHighlights;
    const superccd::EditParams defaults;
    out.reconstructThreshold = std::clamp(
        defaults.reconstructThreshold +
            (channel.reconstructThreshold - defaults.reconstructThreshold) +
            (master.reconstructThreshold - defaults.reconstructThreshold),
        50.0, 99.0);
    out.reconstructNeutralize = std::clamp(
        defaults.reconstructNeutralize +
            (channel.reconstructNeutralize - defaults.reconstructNeutralize) +
            (master.reconstructNeutralize - defaults.reconstructNeutralize),
        0.0, 100.0);
    return out;
}

bool SuperCCDEngine::hasCustomChannelEdits(const superccd::EditParams &params)
{
    const superccd::EditParams neutral;
    return params != neutral;
}

std::vector<float> SuperCCDEngine::buildDualWeightLut(const superccd::SrMergeParams &mergeParams)
{
    std::vector<float> lut(kDualWeightLutSize + 1);
    superccd::SrMergeParams blendParams = mergeParams;
    blendParams.channelMode = superccd::SrChannelMode::Merged;
    for (int i = 0; i <= kDualWeightLutSize; ++i) {
        const double normalizedS = static_cast<double>(i) / static_cast<double>(kDualWeightLutSize);
        lut[static_cast<size_t>(i)] = static_cast<float>(superccd::srBlendWeight(normalizedS, blendParams));
    }
    return lut;
}

RgbImage8 SuperCCDEngine::renderRegionRgb24(const superccd::SceneRenderer &renderer,
                                            double srcX, double srcY, double srcW, double srcH,
                                            int outW, int outH)
{
    RgbImage8 img;
    if (outW <= 0 || outH <= 0) return img;
    std::vector<uint32_t> rgb32(static_cast<size_t>(outW) * static_cast<size_t>(outH));
    renderer.renderRgb32(srcX, srcY, srcW, srcH, outW, outH, rgb32.data(), static_cast<size_t>(outW));

    img.width = outW;
    img.height = outH;
    img.rgb.resize(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 3);
    superccd::parallel::forRows(outH, 32, [&](int y, unsigned) {
        const uint32_t *src = rgb32.data() + static_cast<size_t>(y) * static_cast<size_t>(outW);
        uint8_t *dst = img.rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(outW) * 3;
        for (int x = 0; x < outW; ++x) {
            const uint32_t p = src[x];
            dst[x * 3 + 0] = static_cast<uint8_t>((p >> 16) & 0xffu);
            dst[x * 3 + 1] = static_cast<uint8_t>((p >> 8) & 0xffu);
            dst[x * 3 + 2] = static_cast<uint8_t>(p & 0xffu);
        }
    });
    return img;
}

RgbImage8 SuperCCDEngine::renderDualRegionRgb24(const superccd::SceneImage &sScene,
                                                const superccd::SceneRenderer &sRenderer,
                                                const superccd::SceneRenderer &rRenderer,
                                                const std::vector<float> &weightLut,
                                                double srcX, double srcY, double srcW, double srcH,
                                                int outW, int outH)
{
    RgbImage8 sImg = renderRegionRgb24(sRenderer, srcX, srcY, srcW, srcH, outW, outH);
    const RgbImage8 rImg = renderRegionRgb24(rRenderer, srcX, srcY, srcW, srcH, outW, outH);
    if (!sImg.isValid() || !rImg.isValid() || weightLut.empty()) {
        return RgbImage8();
    }

    const int lutMax = static_cast<int>(weightLut.size()) - 1;
    const double stepX = srcW / static_cast<double>(outW);
    const double stepY = srcH / static_cast<double>(outH);
    const MipSampleInfo mip = selectMip(sScene, stepX, stepY);
    const double invScale = 1.0 / mip.levelScale;

    std::vector<int> x0Table(static_cast<size_t>(outW));
    std::vector<int> x1Table(static_cast<size_t>(outW));
    std::vector<float> fxTable(static_cast<size_t>(outW));
    for (int x = 0; x < outW; ++x) {
        const double sx = std::clamp((srcX + (x + 0.5) * stepX) * invScale - 0.5,
                                     0.0, static_cast<double>(mip.width - 1));
        const int x0 = static_cast<int>(sx);
        x0Table[static_cast<size_t>(x)] = x0;
        x1Table[static_cast<size_t>(x)] = std::min(x0 + 1, mip.width - 1);
        fxTable[static_cast<size_t>(x)] = static_cast<float>(sx - x0);
    }

    const float invR = 1.0f / std::max(sScene.channelCeiling[0], 0.01f);
    const float invG = 1.0f / std::max(sScene.channelCeiling[1], 0.01f);
    const float invB = 1.0f / std::max(sScene.channelCeiling[2], 0.01f);

    superccd::parallel::forRows(outH, 32, [&](int y, unsigned) {
        const double sy = std::clamp((srcY + (y + 0.5) * stepY) * invScale - 0.5,
                                     0.0, static_cast<double>(mip.height - 1));
        const int y0 = static_cast<int>(sy);
        const int y1 = std::min(y0 + 1, mip.height - 1);
        const float fy = static_cast<float>(sy - y0);
        const float *sRow0 = mip.pixels + static_cast<size_t>(y0) * static_cast<size_t>(mip.width) * 3;
        const float *sRow1 = mip.pixels + static_cast<size_t>(y1) * static_cast<size_t>(mip.width) * 3;

        uint8_t *dst = sImg.rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(outW) * 3;
        const uint8_t *rPx = rImg.rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(outW) * 3;

        for (int x = 0; x < outW; ++x) {
            const size_t i0 = static_cast<size_t>(x0Table[static_cast<size_t>(x)]) * 3;
            const size_t i1 = static_cast<size_t>(x1Table[static_cast<size_t>(x)]) * 3;
            const float fx = fxTable[static_cast<size_t>(x)];
            const float w00 = (1.0f - fx) * (1.0f - fy);
            const float w10 = fx * (1.0f - fy);
            const float w01 = (1.0f - fx) * fy;
            const float w11 = fx * fy;
            const float camR = (sRow0[i0 + 0] * w00 + sRow0[i1 + 0] * w10 + sRow1[i0 + 0] * w01 + sRow1[i1 + 0] * w11) * invR;
            const float camG = (sRow0[i0 + 1] * w00 + sRow0[i1 + 1] * w10 + sRow1[i0 + 1] * w01 + sRow1[i1 + 1] * w11) * invG;
            const float camB = (sRow0[i0 + 2] * w00 + sRow0[i1 + 2] * w10 + sRow1[i0 + 2] * w01 + sRow1[i1 + 2] * w11) * invB;
            const float normS = std::clamp(std::max({camR, camG, camB}), 0.0f, 1.0f);
            const float w = weightLut[static_cast<size_t>(static_cast<int>(normS * lutMax + 0.5f))];
            if (w <= 0.0f) continue;
            const uint32_t wInt = static_cast<uint32_t>(w * 256.0f + 0.5f);
            const uint32_t invW = 256u - wInt;
            const size_t o = static_cast<size_t>(x) * 3;
            dst[o + 0] = static_cast<uint8_t>((dst[o + 0] * invW + rPx[o + 0] * wInt + 128u) >> 8);
            dst[o + 1] = static_cast<uint8_t>((dst[o + 1] * invW + rPx[o + 1] * wInt + 128u) >> 8);
            dst[o + 2] = static_cast<uint8_t>((dst[o + 2] * invW + rPx[o + 2] * wInt + 128u) >> 8);
        }
    });
    return sImg;
}

RgbImage8 SuperCCDEngine::renderFullRgb24(const superccd::SceneImage &scene,
                                          const superccd::EditParams &params)
{
    const superccd::SceneRenderer renderer(scene, params);
    return renderRegionRgb24(renderer, 0.0, 0.0, scene.width, scene.height, scene.width, scene.height);
}

RgbImage16 SuperCCDEngine::renderFullRgb16(const superccd::SceneImage &scene,
                                           const superccd::EditParams &params)
{
    RgbImage16 img;
    if (!scene.isValid()) return img;
    const superccd::SceneRenderer renderer(scene, params);
    std::vector<uint16_t> rgbx(static_cast<size_t>(scene.width) * static_cast<size_t>(scene.height) * 4);
    renderer.render(0.0, 0.0, scene.width, scene.height, scene.width, scene.height,
                    rgbx.data(), static_cast<size_t>(scene.width) * 4);
    img.width = scene.width;
    img.height = scene.height;
    img.rgb.resize(static_cast<size_t>(scene.width) * static_cast<size_t>(scene.height) * 3);
    superccd::parallel::forRows(scene.height, 32, [&](int y, unsigned) {
        const uint16_t *src = rgbx.data() + static_cast<size_t>(y) * static_cast<size_t>(scene.width) * 4;
        uint16_t *dst = img.rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(scene.width) * 3;
        for (int x = 0; x < scene.width; ++x) {
            dst[x * 3 + 0] = src[x * 4 + 0];
            dst[x * 3 + 1] = src[x * 4 + 1];
            dst[x * 3 + 2] = src[x * 4 + 2];
        }
    });
    return img;
}

RgbImage8 SuperCCDEngine::renderDualFullRgb24(const superccd::SceneImage &sScene,
                                              const superccd::EditParams &sParams,
                                              const superccd::SceneImage &rScene,
                                              const superccd::EditParams &rParams,
                                              const superccd::SrMergeParams &mergeParams)
{
    const superccd::SceneRenderer sRenderer(sScene, sParams);
    const superccd::SceneRenderer rRenderer(rScene, rParams);
    const std::vector<float> lut = buildDualWeightLut(mergeParams);
    return renderDualRegionRgb24(sScene, sRenderer, rRenderer, lut,
                                 0.0, 0.0, sScene.width, sScene.height, sScene.width, sScene.height);
}

RgbImage16 SuperCCDEngine::renderDualFullRgb16(const superccd::SceneImage &sScene,
                                               const superccd::EditParams &sParams,
                                               const superccd::SceneImage &rScene,
                                               const superccd::EditParams &rParams,
                                               const superccd::SrMergeParams &mergeParams)
{
    RgbImage16 sImg = renderFullRgb16(sScene, sParams);
    const RgbImage16 rImg = renderFullRgb16(rScene, rParams);
    if (!sImg.isValid() || !rImg.isValid()) return RgbImage16();

    const std::vector<float> weightLut = buildDualWeightLut(mergeParams);
    const int lutMax = static_cast<int>(weightLut.size()) - 1;
    const int w = sScene.width;
    const int h = sScene.height;
    const float invR = 1.0f / std::max(sScene.channelCeiling[0], 0.01f);
    const float invG = 1.0f / std::max(sScene.channelCeiling[1], 0.01f);
    const float invB = 1.0f / std::max(sScene.channelCeiling[2], 0.01f);

    superccd::parallel::forRows(h, 32, [&](int y, unsigned) {
        const float *cam = sScene.rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 3;
        uint16_t *dst = sImg.rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 3;
        const uint16_t *rPx = rImg.rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 3;
        for (int x = 0; x < w; ++x) {
            const size_t o = static_cast<size_t>(x) * 3;
            const float normS = std::clamp(
                std::max({cam[o + 0] * invR, cam[o + 1] * invG, cam[o + 2] * invB}), 0.0f, 1.0f);
            const float blend = weightLut[static_cast<size_t>(static_cast<int>(normS * lutMax + 0.5f))];
            if (blend <= 0.0f) continue;
            const float invBlend = 1.0f - blend;
            dst[o + 0] = static_cast<uint16_t>(std::clamp(dst[o + 0] * invBlend + rPx[o + 0] * blend + 0.5f, 0.0f, 65535.0f));
            dst[o + 1] = static_cast<uint16_t>(std::clamp(dst[o + 1] * invBlend + rPx[o + 1] * blend + 0.5f, 0.0f, 65535.0f));
            dst[o + 2] = static_cast<uint16_t>(std::clamp(dst[o + 2] * invBlend + rPx[o + 2] * blend + 0.5f, 0.0f, 65535.0f));
        }
    });
    return sImg;
}
