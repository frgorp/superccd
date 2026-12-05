#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "DngWriter.h"
#include "SuperCCDNativeLayout.h"

#include <algorithm>
#include <cctype>
#include <cinttypes>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <numeric>
#include <string>
#include <vector>

#ifdef HAVE_LIBTIFF
#include <tiffio.h>
#endif

#ifdef HAVE_FLTK_JPEG
extern "C" {
#include <jpeglib.h>
}
#endif

namespace {
#ifndef TIFFTAG_DNGVERSION
#define TIFFTAG_DNGVERSION 50706
#endif
#ifndef TIFFTAG_DNGBACKWARDVERSION
#define TIFFTAG_DNGBACKWARDVERSION 50707
#endif
#ifndef TIFFTAG_UNIQUECAMERAMODEL
#define TIFFTAG_UNIQUECAMERAMODEL 50708
#endif
#ifndef TIFFTAG_CFAPLANECOLOR
#define TIFFTAG_CFAPLANECOLOR 50710
#endif
#ifndef TIFFTAG_CFALAYOUT
#define TIFFTAG_CFALAYOUT 50711
#endif
#ifndef TIFFTAG_BLACKLEVELREPEATDIM
#define TIFFTAG_BLACKLEVELREPEATDIM 50713
#endif
#ifndef TIFFTAG_BLACKLEVEL
#define TIFFTAG_BLACKLEVEL 50714
#endif
#ifndef TIFFTAG_WHITELEVEL
#define TIFFTAG_WHITELEVEL 50717
#endif
#ifndef TIFFTAG_CFAREPEATPATTERNDIM
#define TIFFTAG_CFAREPEATPATTERNDIM 33421
#endif
#ifndef TIFFTAG_CFAPATTERN
#define TIFFTAG_CFAPATTERN 33422
#endif
#ifndef TIFFTAG_COLORMATRIX1
#define TIFFTAG_COLORMATRIX1 50721
#endif
#ifndef TIFFTAG_DEFAULTSCALE
#define TIFFTAG_DEFAULTSCALE 50718
#endif
#ifndef TIFFTAG_DEFAULTCROPORIGIN
#define TIFFTAG_DEFAULTCROPORIGIN 50719
#endif
#ifndef TIFFTAG_ASSHOTNEUTRAL
#define TIFFTAG_ASSHOTNEUTRAL 50727
#endif
#ifndef TIFFTAG_BASELINEEXPOSURE
#define TIFFTAG_BASELINEEXPOSURE 50730
#endif
#ifndef TIFFTAG_BESTQUALITYSCALE
#define TIFFTAG_BESTQUALITYSCALE 50780
#endif
#ifndef TIFFTAG_FNUMBER
#define TIFFTAG_FNUMBER 33437
#endif
#ifndef TIFFTAG_EXPOSURETIME
#define TIFFTAG_EXPOSURETIME 33434
#endif
#ifndef TIFFTAG_ISOSPEEDRATINGS
#define TIFFTAG_ISOSPEEDRATINGS 34855
#endif
#ifndef TIFFTAG_FOCALLENGTH
#define TIFFTAG_FOCALLENGTH 37386
#endif
#ifndef TIFFTAG_DATETIMEORIGINAL
#define TIFFTAG_DATETIMEORIGINAL 36867
#endif
#ifndef TIFFTAG_DATETIMEDIGITIZED
#define TIFFTAG_DATETIMEDIGITIZED 36868
#endif
#ifndef TIFFTAG_LENSMODEL
#define TIFFTAG_LENSMODEL 42036
#endif
#ifndef TIFFTAG_EXIFIFD
#define TIFFTAG_EXIFIFD 34665
#endif
#ifndef TIFFTAG_EXIFVERSION
#define TIFFTAG_EXIFVERSION 36864
#endif
#ifndef TIFFTAG_FLASHPIXVERSION
#define TIFFTAG_FLASHPIXVERSION 40960
#endif
#ifndef TIFFTAG_COLORSPACE
#define TIFFTAG_COLORSPACE 40961
#endif
#ifndef EXIFCOLORSPACE_UNCALIBRATED
#define EXIFCOLORSPACE_UNCALIBRATED 65535
#endif
#ifndef TIFFTAG_PHOTOMETRIC
#define TIFFTAG_PHOTOMETRIC 262
#endif
#ifndef PHOTOMETRIC_RGB
#define PHOTOMETRIC_RGB 2
#endif
#ifndef PHOTOMETRIC_CFA
#define PHOTOMETRIC_CFA 32803
#endif
#ifndef PHOTOMETRIC_LINEARRAW
#define PHOTOMETRIC_LINEARRAW 34892
#endif
#ifndef TIFFTAG_SAMPLEFORMAT
#define TIFFTAG_SAMPLEFORMAT 339
#endif
#ifndef SAMPLEFORMAT_UINT
#define SAMPLEFORMAT_UINT 1
#endif
#ifndef TIFFTAG_ORIENTATION
#define TIFFTAG_ORIENTATION 274
#endif
#ifndef TIFFTAG_SUBFILETYPE
#define TIFFTAG_SUBFILETYPE 254
#endif
#ifndef ORIENTATION_TOPLEFT
#define ORIENTATION_TOPLEFT 1
#endif
#ifndef ORIENTATION_RIGHTTOP
#define ORIENTATION_RIGHTTOP 6
#endif
#ifndef FILETYPE_REDUCEDIMAGE
#define FILETYPE_REDUCEDIMAGE 0x1
#endif

static std::string trimString(const std::string &s)
{
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

#ifdef HAVE_LIBTIFF
static void libtiffErrorHandler(const char * /*module*/, const char * /*fmt*/, va_list /*ap*/)
{
}

static const TIFFFieldInfo dngFieldInfo[] = {
    { TIFFTAG_DNGVERSION, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_BYTE, FIELD_CUSTOM, 1, 1, const_cast<char *>("DNGVersion") },
    { TIFFTAG_DNGBACKWARDVERSION, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_BYTE, FIELD_CUSTOM, 1, 1, const_cast<char *>("DNGBackwardVersion") },
    { TIFFTAG_CFAPLANECOLOR, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_BYTE, FIELD_CUSTOM, 1, 1, const_cast<char *>("CFAPlaneColor") },
    { TIFFTAG_CFALAYOUT, 1, 1, TIFF_SHORT, FIELD_CUSTOM, 1, 0, const_cast<char *>("CFALayout") },
    { TIFFTAG_BLACKLEVELREPEATDIM, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_SHORT, FIELD_CUSTOM, 1, 1, const_cast<char *>("BlackLevelRepeatDim") },
    { TIFFTAG_BLACKLEVEL, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_RATIONAL, FIELD_CUSTOM, 1, 1, const_cast<char *>("BlackLevel") },
    { TIFFTAG_WHITELEVEL, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_LONG, FIELD_CUSTOM, 1, 1, const_cast<char *>("WhiteLevel") },
    { TIFFTAG_CFAREPEATPATTERNDIM, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_SHORT, FIELD_CUSTOM, 1, 1, const_cast<char *>("CFARepeatPatternDim") },
    { TIFFTAG_CFAPATTERN, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_BYTE, FIELD_CUSTOM, 1, 1, const_cast<char *>("CFAPattern") },
    { TIFFTAG_DEFAULTSCALE, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_RATIONAL, FIELD_CUSTOM, 1, 1, const_cast<char *>("DefaultScale") },
    { TIFFTAG_BESTQUALITYSCALE, 1, 1, TIFF_RATIONAL, FIELD_CUSTOM, 1, 0, const_cast<char *>("BestQualityScale") },
    { TIFFTAG_COLORMATRIX1, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_SRATIONAL, FIELD_CUSTOM, 1, 1, const_cast<char *>("ColorMatrix1") },
    { TIFFTAG_ASSHOTNEUTRAL, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_RATIONAL, FIELD_CUSTOM, 1, 1, const_cast<char *>("AsShotNeutral") },
    { TIFFTAG_FNUMBER, 1, 1, TIFF_RATIONAL, FIELD_CUSTOM, 1, 0, const_cast<char *>("FNumber") },
    { TIFFTAG_EXPOSURETIME, 1, 1, TIFF_RATIONAL, FIELD_CUSTOM, 1, 0, const_cast<char *>("ExposureTime") },
    { TIFFTAG_ISOSPEEDRATINGS, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_SHORT, FIELD_CUSTOM, 1, 1, const_cast<char *>("ISOSpeedRatings") },
    { TIFFTAG_FOCALLENGTH, 1, 1, TIFF_RATIONAL, FIELD_CUSTOM, 1, 0, const_cast<char *>("FocalLength") },
    { TIFFTAG_DATETIMEORIGINAL, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_ASCII, FIELD_CUSTOM, 1, 1, const_cast<char *>("DateTimeOriginal") },
    { TIFFTAG_DATETIMEDIGITIZED, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_ASCII, FIELD_CUSTOM, 1, 1, const_cast<char *>("DateTimeDigitized") },
    { TIFFTAG_LENSMODEL, TIFF_VARIABLE2, TIFF_VARIABLE2, TIFF_ASCII, FIELD_CUSTOM, 1, 1, const_cast<char *>("LensModel") },
    { TIFFTAG_EXIFVERSION, 4, 4, TIFF_UNDEFINED, FIELD_CUSTOM, 1, 0, const_cast<char *>("ExifVersion") },
    { TIFFTAG_FLASHPIXVERSION, 4, 4, TIFF_UNDEFINED, FIELD_CUSTOM, 1, 0, const_cast<char *>("FlashPixVersion") },
    { TIFFTAG_COLORSPACE, 1, 1, TIFF_SHORT, FIELD_CUSTOM, 1, 0, const_cast<char *>("ColorSpace") },
};

static bool tiffFieldWantsCount(TIFF *tif, uint32_t tag, TIFFDataType type)
{
    const TIFFField *field = TIFFFindField(tif, tag, type);
    if (!field) {
        return true;
    }
    const int writeCount = TIFFFieldWriteCount(field);
    return TIFFFieldPassCount(field) ||
           writeCount == TIFF_VARIABLE ||
           writeCount == TIFF_VARIABLE2;
}

static void setByteArrayField(TIFF *tif, uint32_t tag, uint32_t count, const uint8_t *values)
{
    if (tiffFieldWantsCount(tif, tag, TIFF_BYTE)) {
        TIFFSetField(tif, tag, count, values);
    } else {
        TIFFSetField(tif, tag, values);
    }
}

static void setShortArrayField(TIFF *tif, uint32_t tag, uint32_t count, const uint16_t *values)
{
    if (tiffFieldWantsCount(tif, tag, TIFF_SHORT)) {
        TIFFSetField(tif, tag, count, values);
    } else {
        TIFFSetField(tif, tag, values);
    }
}

static void setLongArrayField(TIFF *tif, uint32_t tag, uint32_t count, const uint32_t *values)
{
    if (tiffFieldWantsCount(tif, tag, TIFF_LONG)) {
        TIFFSetField(tif, tag, count, values);
    } else {
        TIFFSetField(tif, tag, values);
    }
}

static void setRationalArrayField(TIFF *tif, uint32_t tag, uint32_t count, const float *values)
{
    if (tiffFieldWantsCount(tif, tag, TIFF_RATIONAL)) {
        TIFFSetField(tif, tag, count, values);
    } else {
        TIFFSetField(tif, tag, values);
    }
}

static void setSRationalArrayField(TIFF *tif, uint32_t tag, uint32_t count, const float *values)
{
    if (tiffFieldWantsCount(tif, tag, TIFF_SRATIONAL)) {
        TIFFSetField(tif, tag, count, values);
    } else {
        TIFFSetField(tif, tag, values);
    }
}

static void setSingleSRationalField(TIFF *tif, uint32_t tag, float value)
{
    TIFFSetField(tif, tag, static_cast<double>(value));
}

static void setSingleShortField(TIFF *tif, uint32_t tag, uint16_t value)
{
    if (tiffFieldWantsCount(tif, tag, TIFF_SHORT)) {
        TIFFSetField(tif, tag, static_cast<uint32_t>(1), &value);
    } else {
        TIFFSetField(tif, tag, value);
    }
}

static void setSingleRationalField(TIFF *tif, uint32_t tag, float value)
{
    if (tiffFieldWantsCount(tif, tag, TIFF_RATIONAL)) {
        TIFFSetField(tif, tag, static_cast<uint32_t>(1), &value);
    } else {
        TIFFSetField(tif, tag, static_cast<double>(value));
    }
}

static void writeCommonCaptureMetadata(TIFF *tif, const SuperCCDMetadata &metadata)
{
    TIFFSetField(tif, TIFFTAG_MAKE, metadata.make.c_str());
    TIFFSetField(tif, TIFFTAG_MODEL, metadata.model.c_str());
    TIFFSetField(tif, TIFFTAG_SOFTWARE,
                 metadata.software.empty() ? "superccd2dng" : metadata.software.c_str());
    if (!metadata.dateTime.empty()) {
        TIFFSetField(tif, TIFFTAG_DATETIME, metadata.dateTime.c_str());
    }
}

static bool writeReducedPreviewDirectory(TIFF *tif, const RgbImage8 &thumbnail)
{
    if (!thumbnail.isValid()) {
        return true;
    }

    TIFFSetField(tif, TIFFTAG_SUBFILETYPE, static_cast<uint32_t>(FILETYPE_REDUCEDIMAGE));
    TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, static_cast<uint32_t>(thumbnail.width));
    TIFFSetField(tif, TIFFTAG_IMAGELENGTH, static_cast<uint32_t>(thumbnail.height));
    TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, static_cast<uint16_t>(8));
    TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, static_cast<uint16_t>(3));
    TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, static_cast<uint16_t>(PHOTOMETRIC_RGB));
    TIFFSetField(tif, TIFFTAG_PLANARCONFIG, static_cast<uint16_t>(PLANARCONFIG_CONTIG));
    TIFFSetField(tif, TIFFTAG_COMPRESSION, static_cast<uint16_t>(COMPRESSION_NONE));
    TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, TIFFDefaultStripSize(tif, 0));
    TIFFSetField(tif, TIFFTAG_ORIENTATION, static_cast<uint16_t>(ORIENTATION_TOPLEFT));

    const size_t stride = static_cast<size_t>(thumbnail.width) * 3;
    for (int row = 0; row < thumbnail.height; ++row) {
        const uint8_t *rowPtr = thumbnail.rgb.data() + static_cast<size_t>(row) * stride;
        if (TIFFWriteScanline(tif, const_cast<uint8_t *>(rowPtr), row, 0) < 0) {
            return false;
        }
    }

    return TIFFWriteDirectory(tif) == 1;
}

using ByteVec = std::vector<uint8_t>;

struct ExifEntry {
    uint16_t tag = 0;
    uint16_t type = 0;
    uint32_t count = 0;
    ByteVec value;
};

static uint16_t readUint16(const ByteVec &data, size_t offset, bool littleEndian)
{
    const uint8_t *p = data.data() + offset;
    return littleEndian ? static_cast<uint16_t>(p[0] | (p[1] << 8))
                        : static_cast<uint16_t>((p[0] << 8) | p[1]);
}

static uint32_t readUint32(const ByteVec &data, size_t offset, bool littleEndian)
{
    const uint8_t *p = data.data() + offset;
    if (littleEndian) {
        return static_cast<uint32_t>(p[0]) |
               (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    }
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

static void writeUint16(ByteVec &data, size_t offset, uint16_t value, bool littleEndian)
{
    if (littleEndian) {
        data[offset] = static_cast<uint8_t>(value & 0xFFu);
        data[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFFu);
    } else {
        data[offset] = static_cast<uint8_t>((value >> 8) & 0xFFu);
        data[offset + 1] = static_cast<uint8_t>(value & 0xFFu);
    }
}

static void writeUint32(ByteVec &data, size_t offset, uint32_t value, bool littleEndian)
{
    if (littleEndian) {
        data[offset] = static_cast<uint8_t>(value & 0xFFu);
        data[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFFu);
        data[offset + 2] = static_cast<uint8_t>((value >> 16) & 0xFFu);
        data[offset + 3] = static_cast<uint8_t>((value >> 24) & 0xFFu);
    } else {
        data[offset] = static_cast<uint8_t>((value >> 24) & 0xFFu);
        data[offset + 1] = static_cast<uint8_t>((value >> 16) & 0xFFu);
        data[offset + 2] = static_cast<uint8_t>((value >> 8) & 0xFFu);
        data[offset + 3] = static_cast<uint8_t>(value & 0xFFu);
    }
}

static void appendUint16(ByteVec &data, uint16_t value, bool littleEndian)
{
    const size_t offset = data.size();
    data.resize(offset + 2);
    writeUint16(data, offset, value, littleEndian);
}

static void appendUint32(ByteVec &data, uint32_t value, bool littleEndian)
{
    const size_t offset = data.size();
    data.resize(offset + 4);
    writeUint32(data, offset, value, littleEndian);
}

static ByteVec makeAsciiValue(const std::string &text)
{
    const std::string trimmed = trimString(text);
    if (trimmed.empty()) {
        return {};
    }
    ByteVec bytes(trimmed.begin(), trimmed.end());
    bytes.push_back(0);
    return bytes;
}

static ByteVec makeShortValue(uint16_t value, bool littleEndian)
{
    ByteVec bytes(2, 0);
    writeUint16(bytes, 0, value, littleEndian);
    return bytes;
}

static ByteVec makeRationalValue(double value, bool littleEndian)
{
    if (!(value > 0.0)) {
        return {};
    }
    uint32_t numerator = static_cast<uint32_t>(value * 10000.0 + 0.5);
    uint32_t denominator = 10000;
    const uint32_t divisor = std::gcd(numerator, denominator);
    if (divisor > 1) {
        numerator /= divisor;
        denominator /= divisor;
    }
    if (numerator == 0) {
        numerator = 1;
    }
    ByteVec bytes(8, 0);
    writeUint32(bytes, 0, numerator, littleEndian);
    writeUint32(bytes, 4, denominator, littleEndian);
    return bytes;
}

static bool patchExifDirectoryInPlace(const std::string &outputPath,
                                      const SuperCCDMetadata &metadata,
                                      std::string *error)
{
    std::ifstream in(outputPath, std::ios::binary | std::ios::ate);
    if (!in) {
        if (error) *error = "Could not reopen DNG to patch EXIF metadata.";
        return false;
    }
    const std::streamsize fileSize = in.tellg();
    if (fileSize < 16) {
        if (error) *error = "DNG file too small for EXIF patching.";
        return false;
    }
    ByteVec data(static_cast<size_t>(fileSize));
    in.seekg(0, std::ios::beg);
    if (!in.read(reinterpret_cast<char *>(data.data()), fileSize)) {
        if (error) *error = "Failed to read DNG for EXIF patching.";
        return false;
    }
    in.close();

    const bool littleEndian = (data[0] == 'I' && data[1] == 'I');
    const bool bigEndian = (data[0] == 'M' && data[1] == 'M');
    if (!littleEndian && !bigEndian) {
        if (error) *error = "Unrecognized TIFF byte order in DNG.";
        return false;
    }

    if (readUint16(data, 2, littleEndian) != 42) {
        if (error) *error = "BigTIFF/custom TIFF variants are not supported by the EXIF patcher.";
        return false;
    }

    const uint32_t firstIfdOffset = readUint32(data, 4, littleEndian);
    if (firstIfdOffset == 0 || firstIfdOffset + 2 > data.size()) {
        if (error) *error = "Invalid first IFD offset in DNG.";
        return false;
    }

    const uint16_t entryCount = readUint16(data, firstIfdOffset, littleEndian);
    const size_t entriesStart = static_cast<size_t>(firstIfdOffset) + 2;
    const size_t entriesEnd = entriesStart + static_cast<size_t>(entryCount) * 12;
    if (entriesEnd + 4 > data.size()) {
        if (error) *error = "Primary IFD is truncated in DNG.";
        return false;
    }

    size_t exifValueFieldOffset = 0;
    bool foundExif = false;
    for (uint16_t i = 0; i < entryCount; ++i) {
        const size_t entryOffset = entriesStart + static_cast<size_t>(i) * 12;
        if (readUint16(data, entryOffset, littleEndian) == TIFFTAG_EXIFIFD) {
            exifValueFieldOffset = entryOffset + 8;
            foundExif = true;
            break;
        }
    }
    if (!foundExif) {
        if (error) *error = "Primary DNG directory does not contain an EXIFIFD placeholder.";
        return false;
    }

    std::vector<ExifEntry> entries;
    entries.push_back({TIFFTAG_EXIFVERSION, TIFF_UNDEFINED, 4, {'0', '2', '3', '1'}});
    entries.push_back({TIFFTAG_FLASHPIXVERSION, TIFF_UNDEFINED, 4, {'0', '1', '0', '0'}});
    entries.push_back({TIFFTAG_COLORSPACE, TIFF_SHORT, 1,
                       makeShortValue(EXIFCOLORSPACE_UNCALIBRATED, littleEndian)});

    const ByteVec dateTimeValue = makeAsciiValue(metadata.dateTime);
    if (!dateTimeValue.empty()) {
        entries.push_back({TIFFTAG_DATETIMEORIGINAL, TIFF_ASCII,
                           static_cast<uint32_t>(dateTimeValue.size()), dateTimeValue});
        entries.push_back({TIFFTAG_DATETIMEDIGITIZED, TIFF_ASCII,
                           static_cast<uint32_t>(dateTimeValue.size()), dateTimeValue});
    }
    const ByteVec exposureTimeValue = makeRationalValue(metadata.shutter, littleEndian);
    if (!exposureTimeValue.empty()) {
        entries.push_back({TIFFTAG_EXPOSURETIME, TIFF_RATIONAL, 1, exposureTimeValue});
    }
    const ByteVec fNumberValue = makeRationalValue(metadata.aperture, littleEndian);
    if (!fNumberValue.empty()) {
        entries.push_back({TIFFTAG_FNUMBER, TIFF_RATIONAL, 1, fNumberValue});
    }
    if (metadata.iso > 0 && metadata.iso <= 65535) {
        entries.push_back({TIFFTAG_ISOSPEEDRATINGS, TIFF_SHORT, 1,
                           makeShortValue(static_cast<uint16_t>(metadata.iso), littleEndian)});
    }
    const ByteVec focalLengthValue = makeRationalValue(metadata.focalLength, littleEndian);
    if (!focalLengthValue.empty()) {
        entries.push_back({TIFFTAG_FOCALLENGTH, TIFF_RATIONAL, 1, focalLengthValue});
    }
    const ByteVec lensModelValue = makeAsciiValue(metadata.lensModel);
    if (!lensModelValue.empty()) {
        entries.push_back({TIFFTAG_LENSMODEL, TIFF_ASCII,
                           static_cast<uint32_t>(lensModelValue.size()), lensModelValue});
    }

    std::sort(entries.begin(), entries.end(),
              [](const ExifEntry &a, const ExifEntry &b) { return a.tag < b.tag; });

    ByteVec exifIfd;
    appendUint16(exifIfd, static_cast<uint16_t>(entries.size()), littleEndian);

    ByteVec extraData;
    const uint32_t exifIfdOffset = static_cast<uint32_t>(data.size());
    const uint32_t baseDataOffset =
        exifIfdOffset + 2 + static_cast<uint32_t>(entries.size()) * 12 + 4;
    uint32_t nextDataOffset = baseDataOffset;

    for (const ExifEntry &entry : entries) {
        appendUint16(exifIfd, entry.tag, littleEndian);
        appendUint16(exifIfd, entry.type, littleEndian);
        appendUint32(exifIfd, entry.count, littleEndian);
        if (entry.value.size() <= 4) {
            ByteVec inlineValue = entry.value;
            inlineValue.resize(4, 0);
            exifIfd.insert(exifIfd.end(), inlineValue.begin(), inlineValue.end());
        } else {
            appendUint32(exifIfd, nextDataOffset, littleEndian);
            extraData.insert(extraData.end(), entry.value.begin(), entry.value.end());
            if (extraData.size() & 1) {
                extraData.push_back(0);
            }
            nextDataOffset = baseDataOffset + static_cast<uint32_t>(extraData.size());
        }
    }

    appendUint32(exifIfd, 0, littleEndian);
    exifIfd.insert(exifIfd.end(), extraData.begin(), extraData.end());

    data.insert(data.end(), exifIfd.begin(), exifIfd.end());
    writeUint32(data, exifValueFieldOffset, exifIfdOffset, littleEndian);

    std::ofstream out(outputPath, std::ios::binary | std::ios::trunc);
    if (!out || !out.write(reinterpret_cast<const char *>(data.data()),
                           static_cast<std::streamsize>(data.size()))) {
        if (error) *error = "Could not write patched EXIF metadata to DNG.";
        return false;
    }
    return true;
}

static bool writeDngWithLibTiff(const std::string &outputPath,
                                const std::vector<uint16_t> &buffer,
                                int width,
                                int height,
                                int bitDepth,
                                const SuperCCDMetadata &metadata,
                                bool nativeSuperCcd,
                                std::string &error)
{
    TIFFSetErrorHandler(libtiffErrorHandler);
    TIFF *tif = TIFFOpen(outputPath.c_str(), "w");
    if (!tif) {
        error = "Unable to open output DNG file.";
        return false;
    }

    const uint8_t dngVersion[4] = {1, 4, 0, 0};
    const uint8_t dngBackwardVersion[4] = {1, 1, 0, 0};
    const uint8_t cfaPlaneColor[3] = {0, 1, 2};
    const uint16_t blackLevelRepeatDim[2] = {2, 2};
    const uint16_t blackLevelRepeatDimSingle[2] = {1, 1};
    const uint16_t blackLevelRepeatDimSuperCcd[2] = {2, 4};
    const uint16_t cfaRepeatPatternDim[2] = {2, 2};
    const uint16_t cfaRepeatPatternDimSuperCcd[2] = {2, 4};
    const uint8_t cfaPattern[4] = {1, 2, 0, 1};
    const std::array<uint8_t, 8> cfaPatternSuperCcd = superccd::nativeSuperCcdCfaPattern();
    const float defaultScale[2] = {1.0f, 1.0f};
    const float defaultScaleSuperCcd[2] = {1.0f, 2.0f};

    TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, static_cast<uint32_t>(width));
    TIFFSetField(tif, TIFFTAG_IMAGELENGTH, static_cast<uint32_t>(height));
    TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, static_cast<uint16_t>(bitDepth));
    TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, static_cast<uint16_t>(1));
    TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, static_cast<uint16_t>(PHOTOMETRIC_CFA));
    TIFFSetField(tif, TIFFTAG_PLANARCONFIG, static_cast<uint16_t>(PLANARCONFIG_CONTIG));
    TIFFSetField(tif, TIFFTAG_COMPRESSION, static_cast<uint16_t>(COMPRESSION_NONE));
    TIFFSetField(tif, TIFFTAG_SAMPLEFORMAT, static_cast<uint16_t>(SAMPLEFORMAT_UINT));
    TIFFSetField(tif, TIFFTAG_ORIENTATION, static_cast<uint16_t>(ORIENTATION_TOPLEFT));
    TIFFSetField(tif, TIFFTAG_EXIFIFD, static_cast<uint32_t>(8));

    const tsize_t scanlineSize = TIFFScanlineSize(tif);
    if (scanlineSize <= 0) {
        TIFFClose(tif);
        error = "DNG scanline calculation failed.";
        return false;
    }
    std::vector<uint8_t> rowBuffer(static_cast<size_t>(scanlineSize));
    TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, TIFFDefaultStripSize(tif, 0));

    TIFFMergeFieldInfo(tif, dngFieldInfo,
                       static_cast<uint32_t>(sizeof(dngFieldInfo) / sizeof(dngFieldInfo[0])));

    writeCommonCaptureMetadata(tif, metadata);
    setByteArrayField(tif, TIFFTAG_DNGVERSION, 4, dngVersion);
    setByteArrayField(tif, TIFFTAG_DNGBACKWARDVERSION, 4, dngBackwardVersion);
    setByteArrayField(tif, TIFFTAG_CFAPLANECOLOR, 3, cfaPlaneColor);
    if (nativeSuperCcd) {
        setSingleShortField(tif, TIFFTAG_CFALAYOUT, static_cast<uint16_t>(2));
    }
    if (metadata.hasBlackLevels) {
        if (nativeSuperCcd) {
            const bool uniformBlack =
                std::abs(metadata.blackLevels[0] - metadata.blackLevels[1]) <= 1e-6 &&
                std::abs(metadata.blackLevels[0] - metadata.blackLevels[2]) <= 1e-6 &&
                std::abs(metadata.blackLevels[0] - metadata.blackLevels[3]) <= 1e-6;
            if (uniformBlack) {
                const float singleBlack = static_cast<float>(metadata.blackLevels[0]);
                setShortArrayField(tif, TIFFTAG_BLACKLEVELREPEATDIM, 2, blackLevelRepeatDimSingle);
                setRationalArrayField(tif, TIFFTAG_BLACKLEVEL, 1, &singleBlack);
            } else {
                const std::array<double, 8> mappedBlack =
                    superccd::mapBlackLevelsToNativeSuperCcd(metadata.blackLevels);
                float blackLevelsSuperCcd[8];
                for (size_t i = 0; i < 8; ++i) {
                    blackLevelsSuperCcd[i] = static_cast<float>(mappedBlack[i]);
                }
                setShortArrayField(tif, TIFFTAG_BLACKLEVELREPEATDIM, 2, blackLevelRepeatDimSuperCcd);
                setRationalArrayField(tif, TIFFTAG_BLACKLEVEL, 8, blackLevelsSuperCcd);
            }
        } else {
            const float blackLevels[4] = {
                static_cast<float>(metadata.blackLevels[0]),
                static_cast<float>(metadata.blackLevels[1]),
                static_cast<float>(metadata.blackLevels[2]),
                static_cast<float>(metadata.blackLevels[3])
            };
            setShortArrayField(tif, TIFFTAG_BLACKLEVELREPEATDIM, 2, blackLevelRepeatDim);
            setRationalArrayField(tif, TIFFTAG_BLACKLEVEL, 4, blackLevels);
        }
    }
    if (metadata.whiteLevel > 0) {
        const uint32_t whiteLevel = metadata.whiteLevel;
        setLongArrayField(tif, TIFFTAG_WHITELEVEL, 1, &whiteLevel);
    }
    if (nativeSuperCcd) {
        setShortArrayField(tif, TIFFTAG_CFAREPEATPATTERNDIM, 2, cfaRepeatPatternDimSuperCcd);
        setByteArrayField(tif, TIFFTAG_CFAPATTERN, 8, cfaPatternSuperCcd.data());
        setRationalArrayField(tif, TIFFTAG_DEFAULTSCALE, 2, defaultScaleSuperCcd);
        setSingleRationalField(tif, TIFFTAG_BESTQUALITYSCALE, 1.0f);
    } else {
        setShortArrayField(tif, TIFFTAG_CFAREPEATPATTERNDIM, 2, cfaRepeatPatternDim);
        setByteArrayField(tif, TIFFTAG_CFAPATTERN, 4, cfaPattern);
        setRationalArrayField(tif, TIFFTAG_DEFAULTSCALE, 2, defaultScale);
    }
    if (metadata.hasColorMatrix1) {
        const float colorMatrix1[9] = {
            static_cast<float>(metadata.colorMatrix1[0]),
            static_cast<float>(metadata.colorMatrix1[1]),
            static_cast<float>(metadata.colorMatrix1[2]),
            static_cast<float>(metadata.colorMatrix1[3]),
            static_cast<float>(metadata.colorMatrix1[4]),
            static_cast<float>(metadata.colorMatrix1[5]),
            static_cast<float>(metadata.colorMatrix1[6]),
            static_cast<float>(metadata.colorMatrix1[7]),
            static_cast<float>(metadata.colorMatrix1[8])
        };
        setSRationalArrayField(tif, TIFFTAG_COLORMATRIX1, 9, colorMatrix1);
    }
    if (metadata.hasAsShotNeutral) {
        const float asShotNeutral[3] = {
            static_cast<float>(metadata.asShotNeutral[0]),
            static_cast<float>(metadata.asShotNeutral[1]),
            static_cast<float>(metadata.asShotNeutral[2])
        };
        setRationalArrayField(tif, TIFFTAG_ASSHOTNEUTRAL, 3, asShotNeutral);
    }
    if (metadata.hasBaselineExposure) {
        setSingleSRationalField(tif, TIFFTAG_BASELINEEXPOSURE, static_cast<float>(metadata.baselineExposure));
    }
    if (metadata.hasFlip) {
        uint16_t orientation = 1;
        const int flip = metadata.flip < 0 ? -metadata.flip : metadata.flip;
        if (flip == 3 || flip == 2) orientation = 3;
        else if (flip == 5 || flip == 1) orientation = 8;
        else if (flip == 6) orientation = 6;
        if (metadata.flip < 0) {
            if (flip == 3 || flip == 2) orientation = 2;
            else if (flip == 5 || flip == 1) orientation = 5;
            else if (flip == 6) orientation = 7;
        }
        TIFFSetField(tif, TIFFTAG_ORIENTATION, orientation);
    }

    const size_t bytesPerRow = static_cast<size_t>(width) * sizeof(uint16_t);
    const size_t toCopy = std::min(static_cast<size_t>(scanlineSize), bytesPerRow);
    for (int row = 0; row < height; ++row) {
        std::memset(rowBuffer.data(), 0, rowBuffer.size());
        std::memcpy(rowBuffer.data(), &buffer[static_cast<size_t>(row) * static_cast<size_t>(width)], toCopy);
        if (TIFFWriteScanline(tif, rowBuffer.data(), row, 0) < 0) {
            TIFFClose(tif);
            error = "Failed to write DNG scanline.";
            return false;
        }
    }

    if (!TIFFWriteDirectory(tif)) {
        TIFFClose(tif);
        error = "Failed to finalize primary DNG directory.";
        return false;
    }

    if (!writeReducedPreviewDirectory(tif, metadata.embeddedThumbnail)) {
        TIFFClose(tif);
        error = "Failed to write embedded preview image.";
        return false;
    }

    TIFFClose(tif);
    return patchExifDirectoryInPlace(outputPath, metadata, &error);
}

static bool writeLinearDngWithLibTiff(const std::string &outputPath,
                                      const std::vector<uint16_t> &buffer,
                                      int width,
                                      int height,
                                      int bitDepth,
                                      const SuperCCDMetadata &metadata,
                                      std::string &error)
{
    TIFFSetErrorHandler(libtiffErrorHandler);
    TIFF *tif = TIFFOpen(outputPath.c_str(), "w");
    if (!tif) {
        error = "Unable to open output DNG file.";
        return false;
    }

    const uint8_t dngVersion[4] = {1, 4, 0, 0};
    const uint8_t dngBackwardVersion[4] = {1, 1, 0, 0};

    TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, static_cast<uint32_t>(width));
    TIFFSetField(tif, TIFFTAG_IMAGELENGTH, static_cast<uint32_t>(height));
    TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, static_cast<uint16_t>(bitDepth));
    TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, static_cast<uint16_t>(3));
    TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, static_cast<uint16_t>(PHOTOMETRIC_RGB));
    TIFFSetField(tif, TIFFTAG_PLANARCONFIG, static_cast<uint16_t>(PLANARCONFIG_CONTIG));
    TIFFSetField(tif, TIFFTAG_COMPRESSION, static_cast<uint16_t>(COMPRESSION_NONE));
    TIFFSetField(tif, TIFFTAG_SAMPLEFORMAT, static_cast<uint16_t>(SAMPLEFORMAT_UINT));
    TIFFSetField(tif, TIFFTAG_ORIENTATION, static_cast<uint16_t>(ORIENTATION_TOPLEFT));
    TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, TIFFDefaultStripSize(tif, 0));
    TIFFSetField(tif, TIFFTAG_EXIFIFD, static_cast<uint32_t>(8));

    TIFFMergeFieldInfo(tif, dngFieldInfo,
                       static_cast<uint32_t>(sizeof(dngFieldInfo) / sizeof(dngFieldInfo[0])));
    writeCommonCaptureMetadata(tif, metadata);
    setByteArrayField(tif, TIFFTAG_DNGVERSION, 4, dngVersion);
    setByteArrayField(tif, TIFFTAG_DNGBACKWARDVERSION, 4, dngBackwardVersion);

    const size_t samplesPerRow = static_cast<size_t>(width) * 3;
    for (int row = 0; row < height; ++row) {
        const uint16_t *rowPtr = &buffer[static_cast<size_t>(row) * samplesPerRow];
        if (TIFFWriteScanline(tif, const_cast<uint16_t *>(rowPtr), row, 0) < 0) {
            TIFFClose(tif);
            error = "Failed to write linear DNG scanline.";
            return false;
        }
    }

    if (!TIFFWriteDirectory(tif)) {
        TIFFClose(tif);
        error = "Failed to finalize primary DNG directory.";
        return false;
    }
    if (!writeReducedPreviewDirectory(tif, metadata.embeddedThumbnail)) {
        TIFFClose(tif);
        error = "Failed to write embedded preview image.";
        return false;
    }

    TIFFClose(tif);
    return patchExifDirectoryInPlace(outputPath, metadata, &error);
}

static bool writeRgbTiff16WithLibTiff(const std::string &outputPath,
                                      const RgbImage16 &image,
                                      const SuperCCDMetadata *metadata,
                                      std::string &error)
{
    TIFFSetErrorHandler(libtiffErrorHandler);
    TIFF *tif = TIFFOpen(outputPath.c_str(), "w");
    if (!tif) {
        error = "Unable to open output TIFF file.";
        return false;
    }

    TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, static_cast<uint32_t>(image.width));
    TIFFSetField(tif, TIFFTAG_IMAGELENGTH, static_cast<uint32_t>(image.height));
    TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, static_cast<uint16_t>(16));
    TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, static_cast<uint16_t>(3));
    TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, static_cast<uint16_t>(PHOTOMETRIC_RGB));
    TIFFSetField(tif, TIFFTAG_PLANARCONFIG, static_cast<uint16_t>(PLANARCONFIG_CONTIG));
    TIFFSetField(tif, TIFFTAG_COMPRESSION, static_cast<uint16_t>(COMPRESSION_NONE));
    TIFFSetField(tif, TIFFTAG_SAMPLEFORMAT, static_cast<uint16_t>(SAMPLEFORMAT_UINT));
    TIFFSetField(tif, TIFFTAG_ORIENTATION, static_cast<uint16_t>(ORIENTATION_TOPLEFT));
    TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, TIFFDefaultStripSize(tif, 0));

    if (metadata) {
        writeCommonCaptureMetadata(tif, *metadata);
    } else {
        TIFFSetField(tif, TIFFTAG_SOFTWARE, "superccd2dng");
    }

    const size_t stride = static_cast<size_t>(image.width) * 3;
    for (int y = 0; y < image.height; ++y) {
        const uint16_t *rowPtr = image.rgb.data() + static_cast<size_t>(y) * stride;
        if (TIFFWriteScanline(tif, const_cast<uint16_t *>(rowPtr), y, 0) < 0) {
            TIFFClose(tif);
            error = "Failed to write 16-bit TIFF scanline.";
            return false;
        }
    }

    TIFFClose(tif);
    return true;
}
#endif

} // namespace

bool DngWriter::writeDng(const std::string &outputPath,
                         const std::vector<uint16_t> &buffer,
                         int width,
                         int height,
                         int bitDepth,
                         const SuperCCDMetadata &metadata,
                         std::string &error)
{
    if (width <= 0 || height <= 0 || buffer.empty()) {
        error = "Invalid image data for DNG export.";
        return false;
    }
#ifdef HAVE_LIBTIFF
    return writeDngWithLibTiff(outputPath, buffer, width, height, bitDepth, metadata, false, error);
#else
    (void)outputPath; (void)bitDepth; (void)metadata;
    error = "LibTIFF is required for DNG export.";
    return false;
#endif
}

bool DngWriter::writeNativeSuperCcdDng(const std::string &outputPath,
                                       const std::vector<uint16_t> &buffer,
                                       int width,
                                       int height,
                                       int bitDepth,
                                       const SuperCCDMetadata &metadata,
                                       std::string &error)
{
    if (width <= 0 || height <= 0 || (width & 1) != 0 ||
        buffer.size() < static_cast<size_t>(width) * static_cast<size_t>(height)) {
        error = "Invalid native Super CCD image data for DNG export.";
        return false;
    }
#ifdef HAVE_LIBTIFF
    return writeDngWithLibTiff(outputPath, buffer, width, height, bitDepth, metadata, true, error);
#else
    (void)outputPath; (void)bitDepth; (void)metadata;
    error = "LibTIFF is required for DNG export.";
    return false;
#endif
}

bool DngWriter::writeLinearDng(const std::string &outputPath,
                               const std::vector<uint16_t> &rgbBuffer,
                               int width,
                               int height,
                               int bitDepth,
                               const SuperCCDMetadata &metadata,
                               std::string &error)
{
    if (width <= 0 || height <= 0 ||
        rgbBuffer.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 3) {
        error = "Invalid RGB image data for linear DNG export.";
        return false;
    }
#ifdef HAVE_LIBTIFF
    return writeLinearDngWithLibTiff(outputPath, rgbBuffer, width, height, bitDepth, metadata, error);
#else
    (void)outputPath; (void)bitDepth; (void)metadata;
    error = "LibTIFF is required for DNG export.";
    return false;
#endif
}

bool DngWriter::writeRgbTiff16(const std::string &outputPath,
                              const RgbImage16 &image,
                              const SuperCCDMetadata *metadata,
                              std::string &error)
{
    if (!image.isValid()) {
        error = "Invalid image data for TIFF export.";
        return false;
    }
#ifdef HAVE_LIBTIFF
    return writeRgbTiff16WithLibTiff(outputPath, image, metadata, error);
#else
    (void)outputPath; (void)metadata;
    error = "16-bit TIFF export requires LibTIFF support.";
    return false;
#endif
}

bool DngWriter::writeRgbJpeg(const std::string &outputPath,
                             const RgbImage8 &image,
                             int quality,
                             std::string &error)
{
    if (!image.isValid()) {
        error = "Invalid image data for JPEG export.";
        return false;
    }
#ifdef HAVE_FLTK_JPEG
    FILE *fp = std::fopen(outputPath.c_str(), "wb");
    if (!fp) {
        error = "Unable to open output JPEG file.";
        return false;
    }
    jpeg_compress_struct cinfo{};
    jpeg_error_mgr jerr{};
    cinfo.err = jpeg_std_error(&jerr);
    jpeg_create_compress(&cinfo);
    jpeg_stdio_dest(&cinfo, fp);
    cinfo.image_width = static_cast<JDIMENSION>(image.width);
    cinfo.image_height = static_cast<JDIMENSION>(image.height);
    cinfo.input_components = 3;
    cinfo.in_color_space = JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, std::clamp(quality, 1, 100), TRUE);
    jpeg_start_compress(&cinfo, TRUE);

    const size_t stride = static_cast<size_t>(image.width) * 3;
    for (int y = 0; y < image.height; ++y) {
        JSAMPROW row = const_cast<JSAMPROW>(image.rgb.data() + static_cast<size_t>(y) * stride);
        jpeg_write_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    std::fclose(fp);
    return true;
#else
    (void)outputPath; (void)quality;
    error = "JPEG export is not enabled in this build.";
    return false;
#endif
}
