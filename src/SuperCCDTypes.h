#ifndef SUPERCCDTYPES_H
#define SUPERCCDTYPES_H

#include "SceneRender.h"
#include "SrMerge.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct RgbImage8 {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgb; // Interleaved RGB888, size = width * height * 3

    bool isValid() const
    {
        return width > 0 && height > 0 &&
               rgb.size() >= static_cast<size_t>(width) * static_cast<size_t>(height) * 3;
    }
};

struct RgbImage16 {
    int width = 0;
    int height = 0;
    std::vector<uint16_t> rgb; // Interleaved RGB16, size = width * height * 3

    bool isValid() const
    {
        return width > 0 && height > 0 &&
               rgb.size() >= static_cast<size_t>(width) * static_cast<size_t>(height) * 3;
    }
};

enum class PreviewMethod {
    Reconstruction,
    AmazeDebayer
};

enum class ExportMode {
    RawCfa6MP,
    NativeSuperCcdDng,
    Linear12MPExperimental
};

struct ConversionSettings {
    ExportMode exportMode = ExportMode::NativeSuperCcdDng;
    PreviewMethod previewMethod = PreviewMethod::AmazeDebayer;
    int previewRotation = 0;
    double rHeadroomScale = 1.0;
    double rTransitionStart = 0.90;
    double rTransitionDelay = 0.20;
    double rTransitionSmoothness = 0.50;
    superccd::SrChannelMode srChannelMode = superccd::SrChannelMode::Merged;
    superccd::SrBlendFormula srBlendFormula = superccd::SrBlendFormula::SmoothCurve;
    double rMixStrength = 1.0;
    double s7Mix = 0.5;
    double s7Gamma = 2.2;
    double s7Power = 1.0;
    double sExposureEv = 0.0;
    double sRedGain = 1.0;
    double sBlueGain = 1.0;
    double rExposureEv = 0.0;
    double rRedGain = 1.0;
    double rBlueGain = 1.0;
    double rLumaNoiseReduction = 0.0;
    double lumaNoiseReduction = 0.5;
    double chromaNoiseReduction = 0.5;
    double linearChromaSuppression = 1.0;
    bool correctPreviewOutliers = false;
    bool exportPlaneImages = false;
    bool f200UseBothSets = true;
    bool f200JointDemosaic = false;
    bool removeDefects = true;
};

struct SuperCCDMetadata {
    std::string make;
    std::string model;
    std::string software;
    std::string dateTime;
    std::string lensModel;
    double iso = 0.0;
    double aperture = 0.0;
    double shutter = 0.0;
    double focalLength = 0.0;
    int fujiWidth = 0;
    int flip = 0;
    bool hasFlip = false;
    uint16_t whiteLevel = 0;
    std::array<double, 4> blackLevels = {0.0, 0.0, 0.0, 0.0};
    bool hasBlackLevels = false;
    std::array<double, 3> asShotNeutral = {1.0, 1.0, 1.0};
    bool hasAsShotNeutral = false;
    std::array<double, 9> colorMatrix1 = {
        1.0, 0.0, 0.0,
        0.0, 1.0, 0.0,
        0.0, 0.0, 1.0
    };
    bool hasColorMatrix1 = false;
    double baselineExposure = 0.0;
    bool hasBaselineExposure = false;
    double asShotTint = 0.0;
    bool hasAsShotTint = false;
    std::vector<uint16_t> curve;
    bool hasCurve = false;
    RgbImage8 embeddedThumbnail;
};

#endif // SUPERCCDTYPES_H
