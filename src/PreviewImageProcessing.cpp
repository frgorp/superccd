#include "PreviewImageProcessing.h"
#include "ParallelProcessing.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {

constexpr int kDualWeightLutSize = 1024;

QImage render16WithRenderer(const superccd::SceneRenderer &renderer,
                            const QRectF &source,
                            const QSize &outputSize)
{
    QImage image(outputSize, QImage::Format_RGBX64);
    if (image.isNull()) {
        return image;
    }
    renderer.render(source.x(),
                    source.y(),
                    source.width(),
                    source.height(),
                    outputSize.width(),
                    outputSize.height(),
                    reinterpret_cast<uint16_t *>(image.bits()),
                    static_cast<size_t>(image.bytesPerLine()) / sizeof(uint16_t));
    return image;
}

QImage render16(const superccd::SceneImage &scene,
                const superccd::EditParams &params,
                const QRectF &source,
                const QSize &outputSize)
{
    const superccd::SceneRenderer renderer(scene, params);
    return render16WithRenderer(renderer, source, outputSize);
}

QRectF fullRect(const superccd::SceneImage &scene)
{
    return QRectF(0.0, 0.0, scene.width, scene.height);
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
        if (info.levelScale * 2.0 > step) {
            break;
        }
        info.pixels = mip.rgb.data();
        info.width = mip.width;
        info.height = mip.height;
        info.levelScale *= 2.0;
    }
    return info;
}

QImage renderDual16(const superccd::SceneImage &sScene,
                    const superccd::EditParams &sParams,
                    const superccd::SceneImage &rScene,
                    const superccd::EditParams &rParams,
                    const superccd::SrMergeParams &mergeParams,
                    const QRectF &source,
                    const QSize &outputSize)
{
    if (!sScene.isValid() || !rScene.isValid() || outputSize.isEmpty()) {
        return QImage();
    }

    QImage sImage = render16(sScene, sParams, source, outputSize);
    const QImage rImage = render16(rScene, rParams, source, outputSize);
    if (sImage.isNull() || rImage.isNull()) {
        return QImage();
    }

    const std::vector<float> weightLut = PreviewImageProcessing::buildDualWeightLut(mergeParams);
    const int lutMax = static_cast<int>(weightLut.size()) - 1;
    const int outW = outputSize.width();
    const int outH = outputSize.height();
    const double stepX = source.width() / static_cast<double>(outW);
    const double stepY = source.height() / static_cast<double>(outH);
    const MipSampleInfo mip = selectMip(sScene, stepX, stepY);
    const double invLevelScale = 1.0 / mip.levelScale;

    std::vector<int> x0Table(static_cast<size_t>(outW));
    std::vector<int> x1Table(static_cast<size_t>(outW));
    std::vector<float> fxTable(static_cast<size_t>(outW));
    for (int x = 0; x < outW; ++x) {
        const double sx = std::clamp((source.x() + (x + 0.5) * stepX) * invLevelScale - 0.5,
                                     0.0, static_cast<double>(mip.width - 1));
        const int x0 = static_cast<int>(sx);
        x0Table[static_cast<size_t>(x)] = x0;
        x1Table[static_cast<size_t>(x)] = std::min(x0 + 1, mip.width - 1);
        fxTable[static_cast<size_t>(x)] = static_cast<float>(sx - x0);
    }

    const float invSClipR = 1.0f / std::max(sScene.channelCeiling[0], 0.01f);
    const float invSClipG = 1.0f / std::max(sScene.channelCeiling[1], 0.01f);
    const float invSClipB = 1.0f / std::max(sScene.channelCeiling[2], 0.01f);

    // Blend in-place into sImage to save a full 16-bit allocation.
    superccd::parallel::forRows(outH, 32, [&](int y, unsigned) {
        const double sy = std::clamp((source.y() + (y + 0.5) * stepY) * invLevelScale - 0.5,
                                     0.0, static_cast<double>(mip.height - 1));
        const int y0 = static_cast<int>(sy);
        const int y1 = std::min(y0 + 1, mip.height - 1);
        const float fy = static_cast<float>(sy - y0);
        const float *sRow0 = mip.pixels + static_cast<size_t>(y0) * static_cast<size_t>(mip.width) * 3;
        const float *sRow1 = mip.pixels + static_cast<size_t>(y1) * static_cast<size_t>(mip.width) * 3;

        uint16_t *dst = reinterpret_cast<uint16_t *>(sImage.scanLine(y));
        const uint16_t *rPx = reinterpret_cast<const uint16_t *>(rImage.constScanLine(y));

        for (int x = 0; x < outW; ++x) {
            const size_t i0 = static_cast<size_t>(x0Table[static_cast<size_t>(x)]) * 3;
            const size_t i1 = static_cast<size_t>(x1Table[static_cast<size_t>(x)]) * 3;
            const float fx = fxTable[static_cast<size_t>(x)];
            const float w00 = (1.0f - fx) * (1.0f - fy);
            const float w10 = fx * (1.0f - fy);
            const float w01 = (1.0f - fx) * fy;
            const float w11 = fx * fy;

            const float camR = (sRow0[i0 + 0] * w00 + sRow0[i1 + 0] * w10 +
                                sRow1[i0 + 0] * w01 + sRow1[i1 + 0] * w11) * invSClipR;
            const float camG = (sRow0[i0 + 1] * w00 + sRow0[i1 + 1] * w10 +
                                sRow1[i0 + 1] * w01 + sRow1[i1 + 1] * w11) * invSClipG;
            const float camB = (sRow0[i0 + 2] * w00 + sRow0[i1 + 2] * w10 +
                                sRow1[i0 + 2] * w01 + sRow1[i1 + 2] * w11) * invSClipB;

            const float normS = std::clamp(std::max({camR, camG, camB}), 0.0f, 1.0f);
            const int lutIdx = static_cast<int>(normS * lutMax + 0.5f);
            const float w = weightLut[static_cast<size_t>(lutIdx)];
            if (w <= 0.0f) {
                continue;
            }
            const float invW = 1.0f - w;
            const size_t off = static_cast<size_t>(x) * 4;
            dst[off + 0] = static_cast<uint16_t>(
                std::clamp(dst[off + 0] * invW + rPx[off + 0] * w + 0.5f, 0.0f, 65535.0f));
            dst[off + 1] = static_cast<uint16_t>(
                std::clamp(dst[off + 1] * invW + rPx[off + 1] * w + 0.5f, 0.0f, 65535.0f));
            dst[off + 2] = static_cast<uint16_t>(
                std::clamp(dst[off + 2] * invW + rPx[off + 2] * w + 0.5f, 0.0f, 65535.0f));
            dst[off + 3] = 65535;
        }
    });

    return sImage;
}

} // namespace

superccd::EditParams PreviewImageProcessing::composeEditParams(const superccd::EditParams &channel,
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

bool PreviewImageProcessing::hasCustomChannelEdits(const superccd::EditParams &params)
{
    const superccd::EditParams neutral;
    return params != neutral;
}

std::vector<float> PreviewImageProcessing::buildDualWeightLut(const superccd::SrMergeParams &mergeParams)
{
    std::vector<float> weightLut(kDualWeightLutSize + 1);
    superccd::SrMergeParams blendParams = mergeParams;
    blendParams.channelMode = superccd::SrChannelMode::Merged;
    for (int i = 0; i <= kDualWeightLutSize; ++i) {
        const double normalizedS = static_cast<double>(i) / static_cast<double>(kDualWeightLutSize);
        weightLut[static_cast<size_t>(i)] =
            static_cast<float>(superccd::srBlendWeight(normalizedS, blendParams));
    }
    return weightLut;
}

QImage PreviewImageProcessing::renderRegion8(const superccd::SceneRenderer &renderer,
                                             const QRectF &source,
                                             const QSize &outputSize)
{
    if (outputSize.isEmpty()) {
        return QImage();
    }
    QImage image(outputSize, QImage::Format_RGB32);
    if (image.isNull()) {
        return image;
    }
    renderer.renderRgb32(source.x(),
                         source.y(),
                         source.width(),
                         source.height(),
                         outputSize.width(),
                         outputSize.height(),
                         reinterpret_cast<uint32_t *>(image.bits()),
                         static_cast<size_t>(image.bytesPerLine()) / sizeof(uint32_t));
    return image;
}

QImage PreviewImageProcessing::renderRegion8(const superccd::SceneImage &scene,
                                             const superccd::EditParams &params,
                                             const QRectF &source,
                                             const QSize &outputSize)
{
    const superccd::SceneRenderer renderer(scene, params);
    return renderRegion8(renderer, source, outputSize);
}

QImage PreviewImageProcessing::renderFull8(const superccd::SceneImage &scene,
                                           const superccd::EditParams &params)
{
    return renderRegion8(scene, params, fullRect(scene), QSize(scene.width, scene.height));
}

QImage PreviewImageProcessing::renderFull16(const superccd::SceneImage &scene,
                                            const superccd::EditParams &params)
{
    return render16(scene, params, fullRect(scene), QSize(scene.width, scene.height));
}

QImage PreviewImageProcessing::renderDualRegion8(const superccd::SceneImage &sScene,
                                                 const superccd::SceneRenderer &sRenderer,
                                                 const superccd::SceneRenderer &rRenderer,
                                                 const std::vector<float> &weightLut,
                                                 const QRectF &source,
                                                 const QSize &outputSize)
{
    if (!sScene.isValid() || outputSize.isEmpty() || weightLut.empty()) {
        return QImage();
    }

    QImage sImage = renderRegion8(sRenderer, source, outputSize);
    const QImage rImage = renderRegion8(rRenderer, source, outputSize);
    if (sImage.isNull() || rImage.isNull()) {
        return QImage();
    }

    const int lutMax = static_cast<int>(weightLut.size()) - 1;
    const int outW = outputSize.width();
    const int outH = outputSize.height();
    const double stepX = source.width() / static_cast<double>(outW);
    const double stepY = source.height() / static_cast<double>(outH);
    const MipSampleInfo mip = selectMip(sScene, stepX, stepY);
    const double invLevelScale = 1.0 / mip.levelScale;

    std::vector<int> x0Table(static_cast<size_t>(outW));
    std::vector<int> x1Table(static_cast<size_t>(outW));
    std::vector<float> fxTable(static_cast<size_t>(outW));
    for (int x = 0; x < outW; ++x) {
        const double sx = std::clamp((source.x() + (x + 0.5) * stepX) * invLevelScale - 0.5,
                                     0.0, static_cast<double>(mip.width - 1));
        const int x0 = static_cast<int>(sx);
        x0Table[static_cast<size_t>(x)] = x0;
        x1Table[static_cast<size_t>(x)] = std::min(x0 + 1, mip.width - 1);
        fxTable[static_cast<size_t>(x)] = static_cast<float>(sx - x0);
    }

    const float invSClipR = 1.0f / std::max(sScene.channelCeiling[0], 0.01f);
    const float invSClipG = 1.0f / std::max(sScene.channelCeiling[1], 0.01f);
    const float invSClipB = 1.0f / std::max(sScene.channelCeiling[2], 0.01f);

    // Blend directly in-place on 8-bit RGB32 scanlines.
    superccd::parallel::forRows(outH, 32, [&](int y, unsigned) {
        const double sy = std::clamp((source.y() + (y + 0.5) * stepY) * invLevelScale - 0.5,
                                     0.0, static_cast<double>(mip.height - 1));
        const int y0 = static_cast<int>(sy);
        const int y1 = std::min(y0 + 1, mip.height - 1);
        const float fy = static_cast<float>(sy - y0);
        const float *sRow0 = mip.pixels + static_cast<size_t>(y0) * static_cast<size_t>(mip.width) * 3;
        const float *sRow1 = mip.pixels + static_cast<size_t>(y1) * static_cast<size_t>(mip.width) * 3;

        uint32_t *dst = reinterpret_cast<uint32_t *>(sImage.scanLine(y));
        const uint32_t *rPx = reinterpret_cast<const uint32_t *>(rImage.constScanLine(y));

        for (int x = 0; x < outW; ++x) {
            const size_t i0 = static_cast<size_t>(x0Table[static_cast<size_t>(x)]) * 3;
            const size_t i1 = static_cast<size_t>(x1Table[static_cast<size_t>(x)]) * 3;
            const float fx = fxTable[static_cast<size_t>(x)];
            const float w00 = (1.0f - fx) * (1.0f - fy);
            const float w10 = fx * (1.0f - fy);
            const float w01 = (1.0f - fx) * fy;
            const float w11 = fx * fy;

            const float camR = (sRow0[i0 + 0] * w00 + sRow0[i1 + 0] * w10 +
                                sRow1[i0 + 0] * w01 + sRow1[i1 + 0] * w11) * invSClipR;
            const float camG = (sRow0[i0 + 1] * w00 + sRow0[i1 + 1] * w10 +
                                sRow1[i0 + 1] * w01 + sRow1[i1 + 1] * w11) * invSClipG;
            const float camB = (sRow0[i0 + 2] * w00 + sRow0[i1 + 2] * w10 +
                                sRow1[i0 + 2] * w01 + sRow1[i1 + 2] * w11) * invSClipB;

            const float normS = std::clamp(std::max({camR, camG, camB}), 0.0f, 1.0f);
            const float w = weightLut[static_cast<size_t>(static_cast<int>(normS * lutMax + 0.5f))];
            if (w <= 0.0f) {
                continue;
            }
            const uint32_t wInt = static_cast<uint32_t>(w * 256.0f + 0.5f);
            const uint32_t invW = 256u - wInt;
            const uint32_t sp = dst[x];
            const uint32_t rp = rPx[x];
            const uint32_t r = (((sp >> 16) & 0xffu) * invW + ((rp >> 16) & 0xffu) * wInt + 128u) >> 8;
            const uint32_t g = (((sp >> 8) & 0xffu) * invW + ((rp >> 8) & 0xffu) * wInt + 128u) >> 8;
            const uint32_t b = ((sp & 0xffu) * invW + (rp & 0xffu) * wInt + 128u) >> 8;
            dst[x] = 0xff000000u | (r << 16) | (g << 8) | b;
        }
    });

    return sImage;
}

QImage PreviewImageProcessing::renderDualRegion8(const superccd::SceneImage &sScene,
                                                 const superccd::EditParams &sParams,
                                                 const superccd::SceneImage &rScene,
                                                 const superccd::EditParams &rParams,
                                                 const superccd::SrMergeParams &mergeParams,
                                                 const QRectF &source,
                                                 const QSize &outputSize)
{
    if (!sScene.isValid() || !rScene.isValid() || outputSize.isEmpty()) {
        return QImage();
    }
    const superccd::SceneRenderer sRenderer(sScene, sParams);
    const superccd::SceneRenderer rRenderer(rScene, rParams);
    const std::vector<float> weightLut = buildDualWeightLut(mergeParams);
    return renderDualRegion8(sScene, sRenderer, rRenderer, weightLut, source, outputSize);
}

QImage PreviewImageProcessing::renderDualFull8(const superccd::SceneImage &sScene,
                                               const superccd::EditParams &sParams,
                                               const superccd::SceneImage &rScene,
                                               const superccd::EditParams &rParams,
                                               const superccd::SrMergeParams &mergeParams)
{
    return renderDualRegion8(sScene, sParams, rScene, rParams, mergeParams,
                             fullRect(sScene), QSize(sScene.width, sScene.height));
}

QImage PreviewImageProcessing::renderDualFull16(const superccd::SceneImage &sScene,
                                                const superccd::EditParams &sParams,
                                                const superccd::SceneImage &rScene,
                                                const superccd::EditParams &rParams,
                                                const superccd::SrMergeParams &mergeParams)
{
    return renderDual16(sScene, sParams, rScene, rParams, mergeParams,
                        fullRect(sScene), QSize(sScene.width, sScene.height));
}

void PreviewImageProcessing::sharpen16(QImage &image, double amount)
{
    if (image.format() != QImage::Format_RGBX64) {
        image = image.convertToFormat(QImage::Format_RGBX64);
    }
    superccd::sharpenDisplayRgb(reinterpret_cast<uint16_t *>(image.bits()),
                                image.width(),
                                image.height(),
                                static_cast<size_t>(image.bytesPerLine()) / sizeof(uint16_t),
                                amount,
                                nullptr);
}
