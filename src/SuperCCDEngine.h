#ifndef SUPERCCDENGINE_H
#define SUPERCCDENGINE_H

#include "SceneRender.h"
#include "SrMerge.h"
#include "SuperCCDTypes.h"

#include <array>
#include <cstdint>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

class SuperCCDEngine {
public:
    // Exports a Fujifilm SuperCCD SR RAF file to DNG (Native CFALayout=2 or 6MP CFA,
    // plus optional separate S and R plane DNGs).
    bool process(const std::string &inputPath,
                 const std::string &outputPath,
                 const ConversionSettings &settings,
                 std::string &error);

    // Develops a scene for interactive preview or TIFF/JPEG export, reusing cached
    // per-channel base & final scenes whenever unchanged.
    bool renderScene(const std::string &inputPath,
                     const ConversionSettings &settings,
                     superccd::SceneImagePtr &sceneOut,
                     std::string &error);

    // Quick header-only check returning recommended clockwise rotation degrees (0/90/180/270).
    static int readFileRotationDegrees(const std::string &inputPath);

    // Analyzes the raw S & R sensor planes of inputPath (reusing the cached CFA if
    // already loaded) and returns an optimal blend formula & parameter recommendation.
    bool recommendAutoBlend(const std::string &inputPath,
                            superccd::AutoBlendRecommendation &recommendationOut,
                            std::string &error);

    // Metadata for the currently cached RAF file (valid after renderScene / process).
    const SuperCCDMetadata &cachedMetadata() const { return m_cfaCache.metadata; }
    bool hasCachedMetadata() const { return m_cfaCache.valid; }

    // --- Pure C++ RGB24 / RGB16 rendering helpers ---
    static superccd::EditParams composeEditParams(const superccd::EditParams &channel,
                                                  const superccd::EditParams &master);
    static bool hasCustomChannelEdits(const superccd::EditParams &params);
    static std::vector<float> buildDualWeightLut(const superccd::SrMergeParams &mergeParams);

    static RgbImage8 renderRegionRgb24(const superccd::SceneRenderer &renderer,
                                       double srcX, double srcY, double srcW, double srcH,
                                       int outW, int outH);

    static RgbImage8 renderDualRegionRgb24(const superccd::SceneImage &sScene,
                                           const superccd::SceneRenderer &sRenderer,
                                           const superccd::SceneRenderer &rRenderer,
                                           const std::vector<float> &weightLut,
                                           double srcX, double srcY, double srcW, double srcH,
                                           int outW, int outH);

    static RgbImage8 renderFullRgb24(const superccd::SceneImage &scene,
                                     const superccd::EditParams &params);

    static RgbImage16 renderFullRgb16(const superccd::SceneImage &scene,
                                      const superccd::EditParams &params);

    static RgbImage8 renderDualFullRgb24(const superccd::SceneImage &sScene,
                                         const superccd::EditParams &sParams,
                                         const superccd::SceneImage &rScene,
                                         const superccd::EditParams &rParams,
                                         const superccd::SrMergeParams &mergeParams);

    static RgbImage16 renderDualFullRgb16(const superccd::SceneImage &sScene,
                                          const superccd::EditParams &sParams,
                                          const superccd::SceneImage &rScene,
                                          const superccd::EditParams &rParams,
                                          const superccd::SrMergeParams &mergeParams);

private:
    struct CfaCache {
        std::string inputPath;
        std::int64_t fileMtime = 0;
        std::uint64_t fileSize = 0;
        int width = 0;
        int height = 0;
        int bitDepth = 0;
        SuperCCDMetadata metadata;
        std::vector<uint16_t> sCfa;
        std::vector<uint16_t> rCfa;
        std::vector<uint8_t> channels;
        std::vector<float> projectedR;
        superccd::SrCalibration calibration;
        double nominalWhite = 16383.0;
        bool valid = false;
    };

    struct SceneCacheSlot {
        std::string path;
        std::int64_t fileMtime = 0;
        std::uint64_t fileSize = 0;
        ConversionSettings settings;
        superccd::SceneImagePtr scene;
    };

    bool ensureCfaCache(const std::string &inputPath, std::string &error);
    superccd::SrMergeStats mergeCached(const ConversionSettings &settings,
                                       std::vector<float> &merged);
    bool renderBaseScene(const std::string &inputPath,
                         const ConversionSettings &settings,
                         std::shared_ptr<superccd::SceneImage> &sceneOut,
                         std::string &error);

    CfaCache m_cfaCache;
    std::array<SceneCacheSlot, 3> m_baseScenes;
    std::array<SceneCacheSlot, 3> m_finalScenes;
};

#endif // SUPERCCDENGINE_H
