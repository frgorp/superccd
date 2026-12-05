#ifndef DNGWRITER_H
#define DNGWRITER_H

#include "SuperCCDTypes.h"

#include <cstdint>
#include <string>
#include <vector>

class DngWriter
{
public:
    static bool writeDng(const std::string &outputPath,
                         const std::vector<uint16_t> &buffer,
                         int width,
                         int height,
                         int bitDepth,
                         const SuperCCDMetadata &metadata,
                         std::string &error);

    static bool writeNativeSuperCcdDng(const std::string &outputPath,
                                       const std::vector<uint16_t> &buffer,
                                       int width,
                                       int height,
                                       int bitDepth,
                                       const SuperCCDMetadata &metadata,
                                       std::string &error);

    static bool writeLinearDng(const std::string &outputPath,
                               const std::vector<uint16_t> &rgbBuffer,
                               int width,
                               int height,
                               int bitDepth,
                               const SuperCCDMetadata &metadata,
                               std::string &error);

    static bool writeRgbTiff16(const std::string &outputPath,
                               const RgbImage16 &image,
                               const SuperCCDMetadata *metadata,
                               std::string &error);

    static bool writeRgbJpeg(const std::string &outputPath,
                             const RgbImage8 &image,
                             int quality,
                             std::string &error);
};

#endif // DNGWRITER_H
