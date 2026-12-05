#ifndef PREVIEWIMAGEPROCESSING_H
#define PREVIEWIMAGEPROCESSING_H

#include "SceneRender.h"
#include "SrMerge.h"

#include <QImage>
#include <QRectF>
#include <QSize>
#include <vector>

// QImage adapters around SceneRenderer.
namespace PreviewImageProcessing {

// Combines an independent per-channel EditParams (S or R) with a master Merged EditParams.
superccd::EditParams composeEditParams(const superccd::EditParams &channel,
                                       const superccd::EditParams &master);

// True when a channel's EditParams differs from neutral defaults.
bool hasCustomChannelEdits(const superccd::EditParams &params);

// Precomputes the S->R blend weight LUT for dual-channel rendering.
std::vector<float> buildDualWeightLut(const superccd::SrMergeParams &mergeParams);

// Renders a source rectangle using an already-constructed SceneRenderer.
QImage renderRegion8(const superccd::SceneRenderer &renderer,
                     const QRectF &source,
                     const QSize &outputSize);

// Renders a source rectangle (in scene pixels) for display.
QImage renderRegion8(const superccd::SceneImage &scene,
                     const superccd::EditParams &params,
                     const QRectF &source,
                     const QSize &outputSize);

// Renders the whole scene for display and for the scopes.
QImage renderFull8(const superccd::SceneImage &scene,
                   const superccd::EditParams &params);

// Renders the whole scene to 16-bit sRGB for export.
QImage renderFull16(const superccd::SceneImage &scene,
                    const superccd::EditParams &params);

// Dual-channel S + R blend using pre-built renderers and weight LUT.
QImage renderDualRegion8(const superccd::SceneImage &sScene,
                         const superccd::SceneRenderer &sRenderer,
                         const superccd::SceneRenderer &rRenderer,
                         const std::vector<float> &weightLut,
                         const QRectF &source,
                         const QSize &outputSize);

// Dual-channel S + R blend: renders the S scene with sParams and the R scene
// with rParams, then blends per pixel according to the S luminance through
// superccd::srBlendWeight(normalizedS, mergeParams).
QImage renderDualRegion8(const superccd::SceneImage &sScene,
                         const superccd::EditParams &sParams,
                         const superccd::SceneImage &rScene,
                         const superccd::EditParams &rParams,
                         const superccd::SrMergeParams &mergeParams,
                         const QRectF &source,
                         const QSize &outputSize);

QImage renderDualFull8(const superccd::SceneImage &sScene,
                       const superccd::EditParams &sParams,
                       const superccd::SceneImage &rScene,
                       const superccd::EditParams &rParams,
                       const superccd::SrMergeParams &mergeParams);

QImage renderDualFull16(const superccd::SceneImage &sScene,
                        const superccd::EditParams &sParams,
                        const superccd::SceneImage &rScene,
                        const superccd::EditParams &rParams,
                        const superccd::SrMergeParams &mergeParams);

// Sharpens an already rendered 16-bit image, for exports resized after rendering.
void sharpen16(QImage &image, double amount);

}

#endif // PREVIEWIMAGEPROCESSING_H
