#ifndef AMAZEDEMOSAIC_H
#define AMAZEDEMOSAIC_H

#include "SuperCCDTypes.h"

#include <cstdint>
#include <string>
#include <vector>

bool demosaicSparseBayerAmaze(const std::vector<uint16_t> &cfa,
                              int width,
                              int height,
                              const SuperCCDMetadata &metadata,
                              std::vector<uint16_t> &rgb,
                              int &rgbWidth,
                              int &rgbHeight,
                              std::string &error);

#endif // AMAZEDEMOSAIC_H
