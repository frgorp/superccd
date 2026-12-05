#ifndef SUPERCCDNATIVELAYOUT_H
#define SUPERCCDNATIVELAYOUT_H

#include <array>
#include <cstdint>
#include <string>
#include <vector>

// Packing and metadata helpers for native Fujifilm Super CCD DNG export
// (DNG CFALayout = 2, Staggered Layout A: even 1-based columns offset down
// by 1/2 row).
//
// Internally, superccd operates on LibRaw's 45-degree-rotated diamond canvas
// (canvasWidth x canvasHeight, with fujiWidth photosite steps across the top
// edge). When LibRaw / RawTherapee reads a DNG tagged with CFALayout = 2
// (where fuji_layout = 0):
//
//   fuji_width = dngWidth >> 1
//   canvasW    = dngHeight + fuji_width
//   canvasH    = canvasW - 1
//   filters    = (fuji_width & 1) ? 0x94949494 : 0x49494949
//
// and maps each staggered DNG pixel (row, col) to the diamond canvas via:
//
//   r = fuji_width - 1 + row - (col >> 1)
//   c = row + ((col + 1) >> 1)
//
// This mapping is an exact, lossless bijection with the set of photosites
// populated by both fuji_layout = 1 (S3/S5 Pro RAF) and fuji_layout = 0
// (CFALayout = 2 DNG), with zero dead corner triangles and zero resampling.
//
// For both even and odd fuji_width, the resulting 2x4 repeating CFA pattern
// on the staggered grid is always:
//
//   Row 0: R G B G  (0, 1, 2, 1)
//   Row 1: B G R G  (2, 1, 0, 1)
//
// with (0, 0) at the top-left of the upright landscape frame and vertical
// row pitch equal to 2x horizontal column pitch (DefaultScale = {1.0, 2.0},
// BestQualityScale = 1.0).
namespace superccd {

struct NativeSuperCcdGeometry {
    int dngWidth = 0;   // 2 * fujiWidth (always even)
    int dngHeight = 0;  // canvasWidth - fujiWidth (bounded by canvasHeight)
    int fujiWidth = 0;
};

// Computes the native CFALayout=2 dimensions from LibRaw's diamond canvas
// dimensions and fuji_width.
bool computeNativeSuperCcdGeometry(int canvasWidth,
                                   int canvasHeight,
                                   int fujiWidth,
                                   NativeSuperCcdGeometry &geometry,
                                   std::string &error);

// Packs a 16-bit CFA buffer on LibRaw's 45-degree diamond canvas into the
// unrotated staggered CFALayout=2 Super CCD lattice (dngWidth x dngHeight).
bool packDiamondCfaToNativeSuperCcd(const std::vector<uint16_t> &canvasCfa,
                                    int canvasWidth,
                                    int canvasHeight,
                                    int fujiWidth,
                                    std::vector<uint16_t> &nativeCfa,
                                    NativeSuperCcdGeometry &geometry,
                                    std::string &error);

// Exact inverse (LibRaw / RawTherapee fuji_layout=0 raw2image transform):
// unpacks a staggered CFALayout=2 buffer back onto the 45-degree diamond canvas.
bool unpackNativeSuperCcdToDiamondCfa(const std::vector<uint16_t> &nativeCfa,
                                      int dngWidth,
                                      int dngHeight,
                                      std::vector<uint16_t> &canvasCfa,
                                      int &canvasWidth,
                                      int &canvasHeight,
                                      int &fujiWidth,
                                      std::string &error);

// Returns the 2x4 row-major DNG CFAPattern for CFALayout=2 Super CCD:
// Row 0: R, G, B, G; Row 1: B, G, R, G.
std::array<uint8_t, 8> nativeSuperCcdCfaPattern();

// Maps the 2x2 diamond GBRG black levels {G1, B, R, G2} into the 2x4 row-major
// black-level pattern matching nativeSuperCcdCfaPattern().
std::array<double, 8> mapBlackLevelsToNativeSuperCcd(
    const std::array<double, 4> &diamondBlackLevels);

} // namespace superccd

#endif // SUPERCCDNATIVELAYOUT_H
