#include "SceneDenoise.h"

#include "ParallelProcessing.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace superccd {
namespace {

constexpr int kBlock = 8;
constexpr int kCoefficients = kBlock * kBlock;
// Blocks start every second pixel in both directions: each pixel is covered by
// 16 blocks, which averages away the block structure of the DCT. Color noise has
// almost nothing at the finest scale, so full-size color uses every fourth.
constexpr int kStep = 2;
constexpr int kColorStep = 4;
// Hard threshold of the first pass, in noise deviations.
constexpr float kHardThreshold = 2.7f;
// Share of the flattest blocks that the noise is measured on.
constexpr double kFlatShare = 0.15;
// Share of a channel's recording ceiling from which the local level counts as
// rebuilt rather than recorded.
constexpr float kRecordedShare = 0.98f;
// Upper bound for the measured noise relative to the model: noise of three fully
// correlated channels could reach (1 + 2 + 1)^2 / (1 + 4 + 1) = 2.7 in luminance.
// Highly textured pictures read high, so the bound also limits their error.
constexpr float kMaxMeanSquare = 2.0f;
constexpr float kMaxCoefficient = 3.0f;
// Share of the coarser grain (a 3x3 blur of the removed noise) that a luminance
// setting below the best one puts back, relative to the finest grain.
constexpr float kKeptCoarseGrain = 0.25f;
// Colour is never filtered below this strength (1.0 is the statistically best
// setting). At 1.0 the colour noise peaks that pass for structure survive as a
// woven pattern of short horizontal and vertical streaks on flat areas (a dusk
// sea at ISO 400 shows it plainly); at 1.5 they are gone. Lower settings put
// part of the removed colour noise back as fine grain instead, as luminance
// does below 1.0.
constexpr float kChromaFilterFloor = 1.5f;

struct Plane {
    int width = 0;
    int height = 0;
    std::vector<float> data;

    Plane() = default;
    Plane(int w, int h, float value = 0.0f)
        : width(w), height(h), data(static_cast<size_t>(w) * static_cast<size_t>(h), value)
    {
    }
    float *row(int y) { return data.data() + static_cast<size_t>(y) * static_cast<size_t>(width); }
    const float *row(int y) const
    {
        return data.data() + static_cast<size_t>(y) * static_cast<size_t>(width);
    }
};

struct DctTables {
    float window[kBlock];            // Kaiser window (beta 2) for the aggregation
    alignas(32) float window2d[kCoefficients];

    DctTables()
    {
        const auto besselI0 = [](double x) {
            double sum = 1.0;
            double term = 1.0;
            for (int i = 1; i < 30; ++i) {
                term *= (x / (2.0 * i)) * (x / (2.0 * i));
                sum += term;
            }
            return sum;
        };
        constexpr double kBeta = 2.0;
        for (int n = 0; n < kBlock; ++n) {
            const double t = 2.0 * n / (kBlock - 1) - 1.0;
            window[n] = static_cast<float>(besselI0(kBeta * std::sqrt(1.0 - t * t)) / besselI0(kBeta));
        }
        for (int r = 0; r < kBlock; ++r) {
            for (int c = 0; c < kBlock; ++c) {
                window2d[r * kBlock + c] = window[r] * window[c];
            }
        }
    }
};

const DctTables &tables()
{
    static const DctTables instance;
    return instance;
}

// Orthonormal 8-point DCT-II constants:
// invSqrt8 = 1/sqrt(8), hCm = 0.5 * cos(m * pi / 16).
constexpr float kInvSqrt8 = 0.3535533905932737622f;
constexpr float kHC1 = 0.4903926402016152246f;
constexpr float kHC2 = 0.4619397662556433781f;
constexpr float kHC3 = 0.4157348061512726185f;
constexpr float kHC5 = 0.2777851165098011124f;
constexpr float kHC6 = 0.1913417161825448859f;
constexpr float kHC7 = 0.0975451610080641339f;

// The 2-D DCT as two passes of a 1-D transform over whole rows (8 values at
// once, which the compiler vectorizes into SSE/AVX), with a transpose in between.
// Exact orthonormal DCT-II butterfly using compile-time constants (zero table loads).
inline void transformColumns(const float * __restrict__ in, float * __restrict__ out)
{
    const float *r0 = in + 0 * kBlock;
    const float *r1 = in + 1 * kBlock;
    const float *r2 = in + 2 * kBlock;
    const float *r3 = in + 3 * kBlock;
    const float *r4 = in + 4 * kBlock;
    const float *r5 = in + 5 * kBlock;
    const float *r6 = in + 6 * kBlock;
    const float *r7 = in + 7 * kBlock;

    float *o0 = out + 0 * kBlock;
    float *o1 = out + 1 * kBlock;
    float *o2 = out + 2 * kBlock;
    float *o3 = out + 3 * kBlock;
    float *o4 = out + 4 * kBlock;
    float *o5 = out + 5 * kBlock;
    float *o6 = out + 6 * kBlock;
    float *o7 = out + 7 * kBlock;

    // Split even and odd passes so all intermediates stay in SSE2 XMM registers.
    for (int c = 0; c < kBlock; ++c) {
        const float s0 = r0[c] + r7[c];
        const float s1 = r1[c] + r6[c];
        const float s2 = r2[c] + r5[c];
        const float s3 = r3[c] + r4[c];
        const float t0 = s0 + s3;
        const float t1 = s1 + s2;
        const float t2 = s1 - s2;
        const float t3 = s0 - s3;
        o0[c] = kInvSqrt8 * (t0 + t1);
        o4[c] = kInvSqrt8 * (t0 - t1);
        o2[c] = kHC2 * t3 + kHC6 * t2;
        o6[c] = kHC6 * t3 - kHC2 * t2;
    }
    for (int c = 0; c < kBlock; ++c) {
        const float d0 = r0[c] - r7[c];
        const float d1 = r1[c] - r6[c];
        const float d2 = r2[c] - r5[c];
        const float d3 = r3[c] - r4[c];
        o1[c] = kHC1 * d0 + kHC3 * d1 + kHC5 * d2 + kHC7 * d3;
        o3[c] = kHC3 * d0 - kHC7 * d1 - kHC1 * d2 - kHC5 * d3;
        o5[c] = kHC5 * d0 - kHC1 * d1 + kHC7 * d2 + kHC3 * d3;
        o7[c] = kHC7 * d0 - kHC5 * d1 + kHC3 * d2 - kHC1 * d3;
    }
}

inline void inverseColumns(const float * __restrict__ in, float * __restrict__ out)
{
    const float *r0 = in + 0 * kBlock;
    const float *r1 = in + 1 * kBlock;
    const float *r2 = in + 2 * kBlock;
    const float *r3 = in + 3 * kBlock;
    const float *r4 = in + 4 * kBlock;
    const float *r5 = in + 5 * kBlock;
    const float *r6 = in + 6 * kBlock;
    const float *r7 = in + 7 * kBlock;

    float *o0 = out + 0 * kBlock;
    float *o1 = out + 1 * kBlock;
    float *o2 = out + 2 * kBlock;
    float *o3 = out + 3 * kBlock;
    float *o4 = out + 4 * kBlock;
    float *o5 = out + 5 * kBlock;
    float *o6 = out + 6 * kBlock;
    float *o7 = out + 7 * kBlock;

    for (int c = 0; c < kBlock; ++c) {
        const float y0 = r0[c], y1 = r1[c], y2 = r2[c], y3 = r3[c];
        const float y4 = r4[c], y5 = r5[c], y6 = r6[c], y7 = r7[c];

        const float e0 = kInvSqrt8 * (y0 + y4);
        const float e1 = kInvSqrt8 * (y0 - y4);
        const float e2 = kHC2 * y2 + kHC6 * y6;
        const float e3 = kHC6 * y2 - kHC2 * y6;

        const float s0 = e0 + e2, s3 = e0 - e2;
        const float s1 = e1 + e3, s2 = e1 - e3;

        const float d0 = kHC1 * y1 + kHC3 * y3 + kHC5 * y5 + kHC7 * y7;
        const float d1 = kHC3 * y1 - kHC7 * y3 - kHC1 * y5 - kHC5 * y7;
        const float d2 = kHC5 * y1 - kHC1 * y3 + kHC7 * y5 + kHC3 * y7;
        const float d3 = kHC7 * y1 - kHC5 * y3 + kHC3 * y5 - kHC1 * y7;

        o0[c] = s0 + d0;
        o7[c] = s0 - d0;
        o1[c] = s1 + d1;
        o6[c] = s1 - d1;
        o2[c] = s2 + d2;
        o5[c] = s2 - d2;
        o3[c] = s3 + d3;
        o4[c] = s3 - d3;
    }
}

inline void transpose(const float * __restrict__ in, float * __restrict__ out)
{
    for (int r = 0; r < kBlock; ++r) {
        for (int c = 0; c < kBlock; ++c) {
            out[c * kBlock + r] = in[r * kBlock + c];
        }
    }
}

// out = (D * in * D^T)^T
inline void forwardDct(const float * __restrict__ in, float * __restrict__ out)
{
    alignas(32) float a[kCoefficients];
    alignas(32) float b[kCoefficients];
    transformColumns(in, a);
    transpose(a, b);
    transformColumns(b, out);
}

// Inverse of forwardDct.
inline void inverseDct(const float * __restrict__ in, float * __restrict__ out)
{
    alignas(32) float a[kCoefficients];
    alignas(32) float b[kCoefficients];
    inverseColumns(in, a);
    transpose(a, b);
    inverseColumns(b, out);
}

// Block origins, in rows of blocks. Blocks start every second pixel, but on a
// staggered lattice: x = 2i + (j & 1), y = 2j + (i & 1). With a plain step-2 grid
// every pixel row would sit at the same parity inside all blocks that cover it,
// and the slight shrinking of a gradient by the filter would come out as an
// even/odd row pattern. Staggered, each pixel is seen at both parities.
struct BlockRow {
    std::vector<std::pair<int, int>> origins; // (x, y)
    int top = 0;
    int bottom = 0; // One past the last pixel row covered
};

std::vector<BlockRow> blockRows(int width, int height, int step)
{
    std::vector<BlockRow> rows;
    if (width < kBlock + 1 || height < kBlock + 1) {
        return rows;
    }
    const int shift = step / 2; // Stagger between neighbouring rows and columns
    const int columns = (width - kBlock - shift) / step + 1;
    const int count = (height - kBlock - shift) / step + 1;
    for (int j = 0; j <= count; ++j) {
        BlockRow row;
        const bool edge = j == count; // Last row of blocks along the bottom edge
        for (int i = 0; i < columns; ++i) {
            const int x = step * i + (edge ? 0 : (j & 1) * shift);
            const int y = edge ? height - kBlock : step * j + (i & 1) * shift;
            row.origins.emplace_back(x, y);
        }
        row.origins.emplace_back(width - kBlock, edge ? height - kBlock : step * j);
        row.top = edge ? height - kBlock : step * j;
        row.bottom = edge ? height : step * j + shift + kBlock;
        rows.push_back(std::move(row));
    }
    return rows;
}

inline void loadBlock(const Plane &plane, int x, int y, float *block)
{
    for (int r = 0; r < kBlock; ++r) {
        const float *source = plane.row(y + r) + x;
        for (int c = 0; c < kBlock; ++c) {
            block[r * kBlock + c] = source[c];
        }
    }
}

// Noise per DCT coefficient relative to the model deviation, measured on the
// flattest blocks. A block is chosen for coefficient k by its energy in all the
// other coefficients, so the choice does not depend on the noise being measured
// (choosing by total energy would pick blocks where the noise happens to be
// low, and read low). Blocks near black are left out when there are enough
// others: clipping at black lowers their noise below the model, and being flat
// they would otherwise make up most of the choice.
std::array<float, kCoefficients> measureNoise(const Plane &plane,
                                              const Plane &deviation,
                                              const Plane &recorded,
                                              float blackDeviation)
{
    std::array<float, kCoefficients> profile{};
    const int blocksX = plane.width / kBlock;
    const int blocksY = plane.height / kBlock;
    if (blocksX < 1 || blocksY < 1) {
        return profile;
    }
    constexpr double kMaxBlocks = 12000.0;
    const int stride = std::max(1, static_cast<int>(std::ceil(
        std::sqrt(static_cast<double>(blocksX) * blocksY / kMaxBlocks))));
    const int usedX = (blocksX + stride - 1) / stride;
    const int usedY = (blocksY + stride - 1) / stride;
    const size_t count = static_cast<size_t>(usedX) * static_cast<size_t>(usedY);

    std::vector<float> coefficients(count * kCoefficients);
    std::vector<float> energy(count);
    std::vector<unsigned char> bright(count);
    std::vector<unsigned char> rebuilt(count);
    parallel::forRows(usedY, 4, [&](int by, unsigned) {
        float block[kCoefficients];
        float out[kCoefficients];
        for (int bx = 0; bx < usedX; ++bx) {
            const int x0 = bx * stride * kBlock;
            const int y0 = by * stride * kBlock;
            for (int r = 0; r < kBlock; ++r) {
                const float *values = plane.row(y0 + r) + x0;
                const float *sd = deviation.row(y0 + r) + x0;
                for (int c = 0; c < kBlock; ++c) {
                    block[r * kBlock + c] = values[c] / std::max(sd[c], 1.0e-9f);
                }
            }
            forwardDct(block, out);
            const size_t index = static_cast<size_t>(by) * static_cast<size_t>(usedX) + static_cast<size_t>(bx);
            float sum = 0.0f;
            for (int k = 1; k < kCoefficients; ++k) {
                sum += out[k] * out[k];
            }
            energy[index] = sum;
            bright[index] = deviation.row(y0 + kBlock / 2)[x0 + kBlock / 2] >= 2.0f * blackDeviation;
            rebuilt[index] = std::min({recorded.row(y0)[x0], recorded.row(y0)[x0 + kBlock - 1],
                                       recorded.row(y0 + kBlock / 2)[x0 + kBlock / 2],
                                       recorded.row(y0 + kBlock - 1)[x0],
                                       recorded.row(y0 + kBlock - 1)[x0 + kBlock - 1]}) < 0.5f;
            std::copy(out, out + kCoefficients, coefficients.begin() + static_cast<std::ptrdiff_t>(index * kCoefficients));
        }
    });

    // Highlights rebuilt from other channels carry whatever noise the rebuild
    // gave them, not the camera's: smooth, they would pass for the flattest
    // blocks of all and make the whole picture read clean.
    const size_t recordedCount = count - static_cast<size_t>(std::count(rebuilt.begin(), rebuilt.end(), 1));
    const bool skipRebuilt = recordedCount >= std::max<size_t>(2000, count / 10);
    size_t eligible = count;
    if (skipRebuilt) {
        for (size_t i = 0; i < count; ++i) {
            if (rebuilt[i]) {
                energy[i] = std::numeric_limits<float>::max();
                bright[i] = 0;
            }
        }
        eligible = recordedCount;
    }
    const size_t brightCount = static_cast<size_t>(std::count(bright.begin(), bright.end(), 1));
    const bool skipDark = brightCount >= std::max<size_t>(2000, count / 10);
    if (skipDark) {
        for (size_t i = 0; i < count; ++i) {
            if (!bright[i]) {
                energy[i] = std::numeric_limits<float>::max();
            }
        }
        eligible = brightCount;
    }
    const size_t chosen = std::max<size_t>(std::min<size_t>(eligible, 32),
                                           static_cast<size_t>(static_cast<double>(eligible) * kFlatShare));
    parallel::forRanges(1, kCoefficients, 1, [&](size_t begin, size_t end, unsigned) {
        std::vector<std::pair<float, float>> keyed(count);
        std::vector<float> magnitudes(chosen);
        for (size_t k = begin; k < end; ++k) {
            for (size_t i = 0; i < count; ++i) {
                const float c = coefficients[i * kCoefficients + k];
                keyed[i] = {energy[i] == std::numeric_limits<float>::max() ? energy[i] : energy[i] - c * c,
                            std::fabs(c)};
            }
            std::nth_element(keyed.begin(), keyed.begin() + static_cast<std::ptrdiff_t>(chosen - 1), keyed.end(),
                             [](const auto &a, const auto &b) { return a.first < b.first; });
            for (size_t i = 0; i < chosen; ++i) {
                magnitudes[i] = keyed[i].second;
            }
            const auto middle = magnitudes.begin() + static_cast<std::ptrdiff_t>(chosen / 2);
            std::nth_element(magnitudes.begin(), middle, magnitudes.end());
            profile[k] = std::min(1.4826f * *middle, kMaxCoefficient);
        }
    });

    float meanSquare = 0.0f;
    for (int k = 1; k < kCoefficients; ++k) {
        meanSquare += profile[static_cast<size_t>(k)] * profile[static_cast<size_t>(k)];
    }
    meanSquare /= kCoefficients - 1;
    if (meanSquare > kMaxMeanSquare) {
        const float scale = std::sqrt(kMaxMeanSquare / meanSquare);
        for (float &value : profile) {
            value *= scale;
        }
    }
    profile[0] = 0.0f; // The mean of a block is left to the coarser levels
    return profile;
}

// One sliding-window DCT pass. Without a pilot, coefficients below the threshold
// are dropped; with one, each is scaled by the Wiener gain the pilot gives.
void dctPass(const Plane &input,
             const Plane *pilot,
             const Plane &deviation,
             const std::array<float, kCoefficients> &profile,
             int step,
             Plane &output)
{
    const int width = input.width;
    const int height = input.height;
    const std::vector<BlockRow> rows = blockRows(width, height, step);
    output = Plane(width, height);
    if (rows.empty()) {
        output.data = input.data;
        return;
    }

    struct Band {
        int firstRow = 0;
        int rows = 0;
        std::vector<float> sum;
        std::vector<float> weight;
    };
    const unsigned workers = parallel::availableWorkers();
    std::vector<Band> bands(workers);
    const DctTables &t = tables();
    alignas(32) float hardProfile[kCoefficients];
    alignas(32) float profileSq[kCoefficients];
    for (int k = 0; k < kCoefficients; ++k) {
        const float p = profile[static_cast<size_t>(k)];
        hardProfile[k] = kHardThreshold * p;
        profileSq[k] = p * p;
    }

    parallel::forRanges(0, rows.size(), 4, [&](size_t begin, size_t end, unsigned worker) {
        Band &band = bands[worker];
        band.firstRow = rows[begin].top;
        int bottom = 0;
        for (size_t j = begin; j < end; ++j) {
            band.firstRow = std::min(band.firstRow, rows[j].top);
            bottom = std::max(bottom, rows[j].bottom);
        }
        band.rows = bottom - band.firstRow;
        band.sum.assign(static_cast<size_t>(band.rows) * static_cast<size_t>(width), 0.0f);
        band.weight.assign(band.sum.size(), 0.0f);
        alignas(32) float block[kCoefficients];
        alignas(32) float coefficients[kCoefficients];
        alignas(32) float pilotBlock[kCoefficients];
        alignas(32) float pilotCoefficients[kCoefficients];
        alignas(32) float restored[kCoefficients];
        for (size_t j = begin; j < end; ++j) {
            for (const auto &[x, y] : rows[j].origins) {
                loadBlock(input, x, y, block);
                forwardDct(block, coefficients);
                const float sd = deviation.row(y + kBlock / 2)[x + kBlock / 2];
                float blockWeight = 0.0f;
                if (pilot == nullptr) {
                    int kept = 1;
                    for (int k = 1; k < kCoefficients; ++k) {
                        const float limit = sd * hardProfile[k];
                        if (std::fabs(coefficients[k]) > limit) {
                            ++kept;
                        } else {
                            coefficients[k] = 0.0f;
                        }
                    }
                    blockWeight = 1.0f / static_cast<float>(kept);
                } else {
                    loadBlock(*pilot, x, y, pilotBlock);
                    forwardDct(pilotBlock, pilotCoefficients);
                    const float sd2 = sd * sd;
                    float gainSquares = 1.0f;
                    for (int k = 1; k < kCoefficients; ++k) {
                        const float noise2 = sd2 * profileSq[k];
                        const float p2 = pilotCoefficients[k] * pilotCoefficients[k];
                        const float gain = p2 / (p2 + noise2 + 1.0e-30f);
                        coefficients[k] *= gain;
                        gainSquares += gain * gain;
                    }
                    blockWeight = 1.0f / gainSquares;
                }
                inverseDct(coefficients, restored);
                const float *w2d = t.window2d;
                for (int r = 0; r < kBlock; ++r) {
                    const size_t offset = static_cast<size_t>(y - band.firstRow + r) * static_cast<size_t>(width) +
                                          static_cast<size_t>(x);
                    float * __restrict__ sum = band.sum.data() + offset;
                    float * __restrict__ weight = band.weight.data() + offset;
                    const float * __restrict__ src = restored + r * kBlock;
                    const float * __restrict__ wRow = w2d + r * kBlock;
                    for (int c = 0; c < kBlock; ++c) {
                        const float w = blockWeight * wRow[c];
                        sum[c] += w * src[c];
                        weight[c] += w;
                    }
                }
            }
        }
    });

    parallel::forRanges(0, static_cast<size_t>(height), 16, [&](size_t begin, size_t end, unsigned) {
        std::vector<float> weight(static_cast<size_t>(width));
        for (size_t yIdx = begin; yIdx < end; ++yIdx) {
            const int y = static_cast<int>(yIdx);
            float * __restrict__ out = output.row(y);
            std::fill(weight.begin(), weight.end(), 0.0f);
            for (const Band &band : bands) {
                if (band.rows == 0 || y < band.firstRow || y >= band.firstRow + band.rows) {
                    continue;
                }
                const size_t offset = static_cast<size_t>(y - band.firstRow) * static_cast<size_t>(width);
                const float * __restrict__ bSum = band.sum.data() + offset;
                const float * __restrict__ bWeight = band.weight.data() + offset;
                float * __restrict__ wDst = weight.data();
                for (int x = 0; x < width; ++x) {
                    out[x] += bSum[x];
                    wDst[x] += bWeight[x];
                }
            }
            const float * __restrict__ in = input.row(y);
            const float * __restrict__ wSrc = weight.data();
            for (int x = 0; x < width; ++x) {
                const float w = wSrc[x];
                out[x] = w > 0.0f ? out[x] / w : in[x];
            }
        }
    });
}

// Halves the size with a [1 3 3 1] / 8 kernel centred between pixel pairs.
Plane downsample(const Plane &input)
{
    const int width = (input.width + 1) / 2;
    const int height = (input.height + 1) / 2;
    const auto clampX = [&](int x) { return std::clamp(x, 0, input.width - 1); };
    const auto clampY = [&](int y) { return std::clamp(y, 0, input.height - 1); };
    Plane horizontal(width, input.height);
    parallel::forRows(input.height, 32, [&](int y, unsigned) {
        const float * __restrict__ in = input.row(y);
        float * __restrict__ out = horizontal.row(y);
        if (width > 0) {
            out[0] = (in[0] + 3.0f * in[0] + 3.0f * in[clampX(1)] + in[clampX(2)]) * 0.125f;
        }
        const int safeEnd = std::max(1, (input.width - 2) / 2);
        for (int x = 1; x < safeEnd; ++x) {
            const int c = 2 * x;
            out[x] = (in[c - 1] + 3.0f * (in[c] + in[c + 1]) + in[c + 2]) * 0.125f;
        }
        for (int x = safeEnd; x < width; ++x) {
            const int c = 2 * x;
            out[x] = (in[clampX(c - 1)] + 3.0f * (in[clampX(c)] + in[clampX(c + 1)]) + in[clampX(c + 2)]) * 0.125f;
        }
    });
    Plane output(width, height);
    parallel::forRows(height, 16, [&](int y, unsigned) {
        const int c = 2 * y;
        const float *a = horizontal.row(clampY(c - 1));
        const float *b = horizontal.row(clampY(c));
        const float *d = horizontal.row(clampY(c + 1));
        const float *e = horizontal.row(clampY(c + 2));
        float *out = output.row(y);
        for (int x = 0; x < width; ++x) {
            out[x] = (a[x] + 3.0f * b[x] + 3.0f * d[x] + e[x]) * 0.125f;
        }
    });
    return output;
}

// Bilinear enlargement to width x height, the inverse geometry of downsample.
Plane upsample(const Plane &input, int width, int height)
{
    std::vector<int> x0(static_cast<size_t>(width));
    std::vector<int> x1(static_cast<size_t>(width));
    std::vector<float> fx(static_cast<size_t>(width));
    for (int x = 0; x < width; ++x) {
        const float position = (static_cast<float>(x) - 0.5f) * 0.5f;
        const int base = static_cast<int>(std::floor(position));
        fx[static_cast<size_t>(x)] = position - static_cast<float>(base);
        x0[static_cast<size_t>(x)] = std::clamp(base, 0, input.width - 1);
        x1[static_cast<size_t>(x)] = std::clamp(base + 1, 0, input.width - 1);
    }
    Plane output(width, height);
    parallel::forRows(height, 16, [&](int y, unsigned) {
        const float position = (static_cast<float>(y) - 0.5f) * 0.5f;
        const int base = static_cast<int>(std::floor(position));
        const float fy = position - static_cast<float>(base);
        const float *top = input.row(std::clamp(base, 0, input.height - 1));
        const float *bottom = input.row(std::clamp(base + 1, 0, input.height - 1));
        float *out = output.row(y);
        for (int x = 0; x < width; ++x) {
            const size_t i = static_cast<size_t>(x);
            const float upper = top[x0[i]] + (top[x1[i]] - top[x0[i]]) * fx[i];
            const float lower = bottom[x0[i]] + (bottom[x1[i]] - bottom[x0[i]]) * fx[i];
            out[x] = upper + (lower - upper) * fy;
        }
    });
    return output;
}

// Denoises one level: hard threshold, then Wiener with that result as pilot.
Plane denoiseLevel(const Plane &input,
                   const Plane &deviation,
                   const Plane &recorded,
                   float blackDeviation,
                   float strength,
                   int step,
                   float *measured)
{
    std::array<float, kCoefficients> profile = measureNoise(input, deviation, recorded, blackDeviation);
    if (measured != nullptr) {
        float meanSquare = 0.0f;
        for (int k = 1; k < kCoefficients; ++k) {
            meanSquare += profile[static_cast<size_t>(k)] * profile[static_cast<size_t>(k)];
        }
        *measured = std::sqrt(meanSquare / (kCoefficients - 1));
    }
    for (float &value : profile) {
        value *= strength;
    }
    Plane pilot;
    // The pilot only has to say where the signal is, so it can use half as many
    // blocks (measured: 0.05 dB less, a fifth less time).
    dctPass(input, nullptr, deviation, profile, 2 * step, pilot);
    Plane result;
    dctPass(input, &pilot, deviation, profile, step, result);
    return result;
}

// Denoises a plane and `levels` halvings of it. Each coarser result replaces the
// low frequencies of the finer one, which reaches grain and blotches larger
// than a block. step is the block spacing at this level (coarser levels use kStep).
Plane denoisePyramid(const Plane &input,
                     const Plane &deviation,
                     const Plane &recorded,
                     float blackDeviation,
                     int levels,
                     float strength,
                     int step,
                     float *measured)
{
    const bool coarser = levels > 0 && std::min(input.width, input.height) >= 4 * kBlock;
    Plane coarse;
    if (coarser) {
        coarse = denoisePyramid(downsample(input), downsample(deviation), downsample(recorded), blackDeviation,
                                levels - 1, strength,
                                kStep, nullptr);
    }
    Plane result = denoiseLevel(input, deviation, recorded, blackDeviation, strength, step, measured);
    if (coarser) {
        const Plane low = upsample(downsample(result), result.width, result.height);
        const Plane replacement = upsample(coarse, result.width, result.height);
        parallel::forRanges(0, result.data.size(), 1 << 16, [&](size_t begin, size_t end, unsigned) {
            for (size_t i = begin; i < end; ++i) {
                result.data[i] += replacement.data[i] - low.data[i];
            }
        });
    }
    return result;
}

// Separable 5x5 (radius=2) box blur of all 3 RGB channels in one read of scene.rgb.
void smoothRgbChannels(const SceneImage &scene, Plane outPlanes[3])
{
    const int width = scene.width;
    const int height = scene.height;
    constexpr int kRadius = 2;
    constexpr float kScale = 0.2f;
    Plane horiz[3] = {Plane(width, height), Plane(width, height), Plane(width, height)};

    parallel::forRows(height, 32, [&](int y, unsigned) {
        const float * __restrict__ in =
            scene.rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(width) * 3;
        float * __restrict__ h0 = horiz[0].row(y);
        float * __restrict__ h1 = horiz[1].row(y);
        float * __restrict__ h2 = horiz[2].row(y);
        const int leftEnd = std::min(kRadius, width);
        for (int x = 0; x < leftEnd; ++x) {
            float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
            for (int d = -kRadius; d <= kRadius; ++d) {
                const size_t idx = static_cast<size_t>(std::clamp(x + d, 0, width - 1)) * 3;
                s0 += in[idx + 0];
                s1 += in[idx + 1];
                s2 += in[idx + 2];
            }
            h0[x] = s0 * kScale;
            h1[x] = s1 * kScale;
            h2[x] = s2 * kScale;
        }
        const int innerEnd = width - kRadius;
        for (int x = kRadius; x < innerEnd; ++x) {
            const float *p = in + static_cast<size_t>(x - 2) * 3;
            h0[x] = (p[0] + p[3] + p[6] + p[9] + p[12]) * kScale;
            h1[x] = (p[1] + p[4] + p[7] + p[10] + p[13]) * kScale;
            h2[x] = (p[2] + p[5] + p[8] + p[11] + p[14]) * kScale;
        }
        for (int x = std::max(leftEnd, innerEnd); x < width; ++x) {
            float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
            for (int d = -kRadius; d <= kRadius; ++d) {
                const size_t idx = static_cast<size_t>(std::clamp(x + d, 0, width - 1)) * 3;
                s0 += in[idx + 0];
                s1 += in[idx + 1];
                s2 += in[idx + 2];
            }
            h0[x] = s0 * kScale;
            h1[x] = s1 * kScale;
            h2[x] = s2 * kScale;
        }
    });

    for (int c = 0; c < 3; ++c) {
        outPlanes[c] = Plane(width, height);
    }
    parallel::forRows(height, 32, [&](int y, unsigned) {
        const int y0 = std::clamp(y - 2, 0, height - 1);
        const int y1 = std::clamp(y - 1, 0, height - 1);
        const int y2 = y;
        const int y3 = std::clamp(y + 1, 0, height - 1);
        const int y4 = std::clamp(y + 2, 0, height - 1);
        for (int c = 0; c < 3; ++c) {
            const float * __restrict__ r0 = horiz[c].row(y0);
            const float * __restrict__ r1 = horiz[c].row(y1);
            const float * __restrict__ r2 = horiz[c].row(y2);
            const float * __restrict__ r3 = horiz[c].row(y3);
            const float * __restrict__ r4 = horiz[c].row(y4);
            float * __restrict__ out = outPlanes[c].row(y);
            for (int x = 0; x < width; ++x) {
                out[x] = (r0[x] + r1[x] + r2[x] + r3[x] + r4[x]) * kScale;
            }
        }
    });
}

} // namespace

void reduceSceneNoise(SceneImage &scene, double luminance, double chroma, NoiseReductionReport *report)
{
    const auto started = std::chrono::steady_clock::now();
    const float lumaStrength = static_cast<float>(2.0 * std::clamp(luminance, 0.0, 1.0));
    const float chromaStrength = static_cast<float>(2.0 * std::clamp(chroma, 0.0, 1.0));
    if (!scene.isValid() || (lumaStrength <= 0.0f && chromaStrength <= 0.0f) ||
        std::min(scene.width, scene.height) < 2 * kBlock) {
        return;
    }
    const int width = scene.width;
    const int height = scene.height;
    const size_t pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
    const float mul[3] = {static_cast<float>(scene.asShotMul[0]), static_cast<float>(scene.asShotMul[1]),
                          static_cast<float>(scene.asShotMul[2])};

    // Model variance of each white-balanced channel, from the local level.
    // recorded is 1 where every channel is under the level where the camera
    // stopped recording, 0 where the values were rebuilt.
    Plane variance[3];
    Plane recorded(width, height, 1.0f);
    float blackVariance[3] = {};
    smoothRgbChannels(scene, variance);
    const float scales[3] = {
        (mul[0] / mul[1]) * (mul[0] / mul[1]),
        1.0f,
        (mul[2] / mul[1]) * (mul[2] / mul[1])};
    const float ceilings[3] = {
        kRecordedShare * scene.recordedCeiling[0],
        kRecordedShare * scene.recordedCeiling[1],
        kRecordedShare * scene.recordedCeiling[2]};
    const float blackSigma = scene.noise.sigma(0.0f);
    for (int c = 0; c < 3; ++c) {
        blackVariance[c] = blackSigma * blackSigma * scales[c];
    }
    parallel::forRanges(0, pixelCount, 1 << 16, [&](size_t begin, size_t end, unsigned) {
        float * __restrict__ v0 = variance[0].data.data();
        float * __restrict__ v1 = variance[1].data.data();
        float * __restrict__ v2 = variance[2].data.data();
        float * __restrict__ rec = recorded.data.data();
        for (size_t i = begin; i < end; ++i) {
            const float p0 = v0[i];
            const float p1 = v1[i];
            const float p2 = v2[i];
            if (p0 >= ceilings[0] || p1 >= ceilings[1] || p2 >= ceilings[2]) {
                rec[i] = 0.0f;
            }
            const float sd0 = scene.noise.sigma(p0);
            const float sd1 = scene.noise.sigma(p1);
            const float sd2 = scene.noise.sigma(p2);
            v0[i] = sd0 * sd0 * scales[0];
            v1[i] = sd1 * sd1 * scales[1];
            v2[i] = sd2 * sd2 * scales[2];
        }
    });

    // Y = (r + 2g + b) / 4, C1 = r - g, C2 = b - g, on white-balanced values
    // (green as is). The inverse is exact, so untouched channels come back as
    // they were.
    const float red = mul[0] / mul[1];
    const float blue = mul[2] / mul[1];
    Plane channels[3] = {Plane(width, height), Plane(width, height), Plane(width, height)};
    parallel::forRanges(0, pixelCount, 1 << 16, [&](size_t begin, size_t end, unsigned) {
        for (size_t i = begin; i < end; ++i) {
            const float r = scene.rgb[i * 3 + 0] * red;
            const float g = scene.rgb[i * 3 + 1];
            const float b = scene.rgb[i * 3 + 2] * blue;
            channels[0].data[i] = (r + 2.0f * g + b) * 0.25f;
            channels[1].data[i] = r - g;
            channels[2].data[i] = b - g;
        }
    });

    for (int channel = 0; channel < 3; ++channel) {
        float strength = channel == 0 ? lumaStrength : chromaStrength;
        if (strength <= 0.0f) {
            continue;
        }
        // Below the statistically best setting, luminance is filtered at that
        // setting and part of the removed grain is put back (colour: below
        // kChromaFilterFloor). Filtering for less
        // noise than there is would instead keep the noise peaks that happen to
        // pass for structure, which come out as worm-like patterns on smooth
        // areas. The grain is put back finest first: the camera's grain also has
        // a 2-4 pixel part that, on its own, forms a labyrinth pattern.
        float keptNoise = 0.0f;
        const float floor = channel == 0 ? 1.0f : kChromaFilterFloor;
        if (strength < floor) {
            // Squared, so that low settings take away grain gently.
            const float share = strength / floor;
            keptNoise = 1.0f - share * share;
            strength = floor;
        }
        const Plane original = keptNoise > 0.0f ? channels[channel] : Plane();
        Plane deviation(width, height);
        parallel::forRanges(0, pixelCount, 1 << 16, [&](size_t begin, size_t end, unsigned) {
            for (size_t i = begin; i < end; ++i) {
                const float vr = variance[0].data[i];
                const float vg = variance[1].data[i];
                const float vb = variance[2].data[i];
                const float v = channel == 0 ? (vr + 4.0f * vg + vb) * 0.0625f
                                             : (channel == 1 ? vr + vg : vb + vg);
                deviation.data[i] = std::sqrt(v);
            }
        });
        // Luminance grain is fine, color noise forms blotches several blocks wide.
        const int levels = channel == 0 ? 1 : 2;
        float measured = 0.0f;
        const float blackDeviation = std::sqrt(
            channel == 0 ? (blackVariance[0] + 4.0f * blackVariance[1] + blackVariance[2]) * 0.0625f
                         : blackVariance[1] + blackVariance[channel == 1 ? 0 : 2]);
        channels[channel] =
            denoisePyramid(channels[channel], deviation, recorded, blackDeviation, levels, strength,
                           channel == 0 ? kStep : kColorStep, &measured);
        if (keptNoise > 0.0f) {
            Plane &filtered = channels[channel];
            Plane removed(width, height);
            parallel::forRanges(0, pixelCount, 1 << 16, [&](size_t begin, size_t end, unsigned) {
                for (size_t i = begin; i < end; ++i) {
                    removed.data[i] = original.data[i] - filtered.data[i];
                }
            });
            parallel::forRows(height, 16, [&](int y, unsigned) {
                const float *above = removed.row(std::max(y - 1, 0));
                const float *here = removed.row(y);
                const float *below = removed.row(std::min(y + 1, height - 1));
                float *out = filtered.row(y);
                for (int x = 0; x < width; ++x) {
                    const int l = std::max(x - 1, 0);
                    const int r = std::min(x + 1, width - 1);
                    const float coarse =
                        (above[l] + 2.0f * above[x] + above[r] + 2.0f * (here[l] + here[r]) + 4.0f * here[x] +
                         below[l] + 2.0f * below[x] + below[r]) * 0.0625f;
                    out[x] += keptNoise * (here[x] - (1.0f - kKeptCoarseGrain) * coarse);
                }
            });
        }
        if (report != nullptr) {
            report->measuredToModel[static_cast<size_t>(channel)] = measured;
        }
    }

    parallel::forRanges(0, pixelCount, 1 << 16, [&](size_t begin, size_t end, unsigned) {
        for (size_t i = begin; i < end; ++i) {
            const float y = channels[0].data[i];
            const float c1 = channels[1].data[i];
            const float c2 = channels[2].data[i];
            const float g = y - (c1 + c2) * 0.25f;
            scene.rgb[i * 3 + 0] = (g + c1) / red;
            scene.rgb[i * 3 + 1] = g;
            scene.rgb[i * 3 + 2] = (g + c2) / blue;
        }
    });

    if (report != nullptr) {
        report->milliseconds =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    }
}

} // namespace superccd
