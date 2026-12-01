// LdEncoder — writes MoTeC-compatible binary .ld files + XML .ldx beacon companions.
// The layout is the exact inverse of DecodeMotecLd() in MotecToCSV.cpp:
//   - U32 @8            = absolute address of first channel block (chain head)
//   - driver name       NUL-terminated, offset 158, max 64 chars
//   - vehicle name      NUL-terminated, offset 222, max 128 chars
//   - track name        NUL-terminated, offset 350, max 128 chars
//   - per block: nextBlock U32 @+4, dataStart U32 @+8, count U32 @+12, type U16 @+18 (7 = float),
//     entrySize U16 @+20 (4), frequency I16 @+22 (>0), decimalShift I16 @+30 (0 for floats)
//   - name NUL-terminated [base+32, base+64); unit NUL-terminated [base+72, base+80)
// All channels are written as type 7 / entrySize 4 (raw IEEE float32 LE), which the decoder
// reads with no scaling — the simplest path it fully supports.

#include "LdEncoder.h"

#include <cstdio>
#include <cstring>
#include <cmath>
#include <cerrno>
#include <ctime>
#ifdef _WIN32
#   include <direct.h>
#endif

namespace {

const size_t kHeaderSize = 0x6E2;
const size_t kEventBlockSize = 0x482;
const size_t kChannelMetadataStart = kHeaderSize + kEventBlockSize;
const size_t kChannelMetadataStride = 124;

size_t align16(size_t value) {
    return (value + 15u) & ~static_cast<size_t>(15u);
}

void putU32(std::vector<unsigned char>& buf, size_t offset, unsigned long value) {
    for (int i = 0; i < 4 && offset + static_cast<size_t>(i) < buf.size(); ++i)
        buf[offset + static_cast<size_t>(i)] = static_cast<unsigned char>((value >> (8 * i)) & 0xFF);
}

void putU16(std::vector<unsigned char>& buf, size_t offset, unsigned short value) {
    for (int i = 0; i < 2 && offset + static_cast<size_t>(i) < buf.size(); ++i)
        buf[offset + static_cast<size_t>(i)] = static_cast<unsigned char>((value >> (8 * i)) & 0xFF);
}

void writeTextField(std::vector<unsigned char>& buf, size_t offset, const std::string& text, size_t maxChars) {
    // NUL-terminated field: at most maxChars characters + terminating zero.
    for (size_t i = 0; i < maxChars && i < text.size() && offset + i < buf.size(); ++i)
        buf[offset + i] = static_cast<unsigned char>(text[i]);
}

void writeFloat32(std::vector<unsigned char>& buf, size_t offset, float value) {
    if (!std::isfinite(static_cast<double>(value)))
        value = 0.0f;   // keep the file clean for i2 import
    unsigned int bits = 0u;
    std::memcpy(&bits, &value, sizeof(bits));
    putU32(buf, offset, static_cast<unsigned long>(bits));
}

// Builds the complete .ld image in memory. Returns false if no channel is usable.
bool buildLdBuffer(const LdExportOptions& opts, const std::vector<LdChannelData>& channelsIn,
                   std::vector<unsigned char>& out) {
    // Keep only valid channels (non-empty name + samples).
    std::vector<const LdChannelData*> chans;
    for (size_t i = 0; i < channelsIn.size(); ++i)
        if (channelsIn[i].valid())
            chans.push_back(&channelsIn[i]);
    const size_t nBlocks = chans.size();
    if (nBlocks == 0)
        return false;

    size_t dataAreaStart = align16(kChannelMetadataStart + nBlocks * kChannelMetadataStride);
    std::vector<size_t> channelDataOffset(nBlocks);
    size_t totalSize = dataAreaStart;
    for (size_t i = 0; i < nBlocks; ++i) {
        channelDataOffset[i] = totalSize;
        totalSize += chans[i]->values.size() * sizeof(float);
    }

    out.assign(totalSize, 0);

    putU32(out, 0, 0x40);                                               // MoTeC ADL log marker
    putU32(out, 8, static_cast<unsigned long>(kChannelMetadataStart));  // first channel record
    putU32(out, 12, static_cast<unsigned long>(channelDataOffset[0]));  // first channel samples
    putU32(out, 0x24, static_cast<unsigned long>(kHeaderSize));         // event block

    // These fixed ADL header fields are present in the bundled valid MoTeC logs.
    writeFloat32(out, 0x40, 48.0f);
    putU16(out, 0x44, 15);
    putU32(out, 0x46, 12007);
    writeTextField(out, 0x4A, "ADL", 8);
    putU16(out, 0x52, 420);
    putU16(out, 0x54, 128);
    putU32(out, 0x56, static_cast<unsigned long>(nBlocks));
    putU32(out, 0x5DE, 0x00D20822);

    const std::time_t now = std::time(NULL);
    const std::tm* localTime = std::localtime(&now);
    if (localTime) {
        char date[16] = {};
        char time[16] = {};
        if (std::strftime(date, sizeof(date), "%d/%m/%Y", localTime) > 0)
            writeTextField(out, 0x5E, date, 15);
        if (std::strftime(time, sizeof(time), "%H:%M:%S", localTime) > 0)
            writeTextField(out, 0x7E, time, 15);
    }

    writeTextField(out, 0x9E, opts.driverName, 63);
    writeTextField(out, 0xDE, opts.vehicleName, 63);
    writeTextField(out, 0x15E, opts.trackName, 63);
    writeTextField(out, 0x624, "Live capture export", 63);

    // The ADL header repeats the first channel's data descriptor.
    putU32(out, 0x10, static_cast<unsigned long>(chans[0]->values.size()));
    putU32(out, 0x14, 7ul << 16);                                      // counter=0, type=float32
    putU16(out, 0x18, 4);
    int firstFrequency = chans[0]->frequencyHz;
    if (firstFrequency <= 0) firstFrequency = 60;
    if (firstFrequency > 32767) firstFrequency = 32767;
    putU16(out, 0x1A, static_cast<unsigned short>(firstFrequency));
    putU16(out, 0x1E, 1);                                               // multiplier
    putU16(out, 0x20, 1);                                               // scale

    for (size_t i = 0; i < nBlocks; ++i) {
        const size_t base = kChannelMetadataStart + i * kChannelMetadataStride;
        putU32(out, base, static_cast<unsigned long>(i > 0 ? base - kChannelMetadataStride : 0));
        putU32(out, base + 4, static_cast<unsigned long>(
            i + 1 < nBlocks ? base + kChannelMetadataStride : 0));
        putU32(out, base + 8, static_cast<unsigned long>(channelDataOffset[i]));
        putU32(out, base + 12, static_cast<unsigned long>(chans[i]->values.size()));
        putU16(out, base + 18, 7);      // data type: float32
        putU16(out, base + 20, 4);      // entry size
        int freq = chans[i]->frequencyHz;
        if (freq <= 0) freq = 60;
        if (freq > 32767) freq = 32767;
        putU16(out, base + 22, static_cast<unsigned short>(freq));
        putU16(out, base + 26, 1);      // multiplier
        putU16(out, base + 28, 1);      // scale

        writeTextField(out, base + 32, chans[i]->name, 31);
        writeTextField(out, base + 72, chans[i]->unit, 11);

        for (size_t s = 0; s < chans[i]->values.size(); ++s)
            writeFloat32(out, channelDataOffset[i] + s * sizeof(float), chans[i]->values[s]);
    }
    return true;
}

bool writeFileBytes(const std::string& path, const unsigned char* bytes, size_t count) {
#ifdef _WIN32
    FILE* fp = NULL;
    if (fopen_s(&fp, path.c_str(), "wb") != 0 || !fp)
        return false;
#else
    FILE* fp = std::fopen(path.c_str(), "wb");
#endif
    if (!fp)
        return false;
    const size_t written = count ? std::fwrite(bytes, 1, count, fp) : 0;
    const int closeResult = std::fclose(fp);
    return written == count && closeResult == 0;
}

} // namespace

bool WriteLdFile(const std::string& path, const LdExportOptions& opts,
                 const std::vector<LdChannelData>& channels) {
    if (channels.empty())
        return false;
    std::vector<unsigned char> buffer;
    if (!buildLdBuffer(opts, channels, buffer))
        return false;
    return writeFileBytes(path, &buffer[0], buffer.size());
}

bool WriteLdxBeacons(const std::string& ldxPath, const std::vector<int64_t>& beaconTimesUs) {
#ifdef _WIN32
    FILE* fp = NULL;
    if (fopen_s(&fp, ldxPath.c_str(), "wb") != 0 || !fp)
        return false;
#else
    FILE* fp = std::fopen(ldxPath.c_str(), "wb");
#endif
    if (!fp)
        return false;

    const char header[] = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                          "<LDXFile Version=\"1.6\"><Layers><Layer><MarkerBlock>\n"
                          "  <MarkerGroup Name=\"Beacons\" Index=\"5\">\n";
    bool ok = std::fwrite(header, 1, sizeof(header) - 1, fp) == sizeof(header) - 1;

    for (size_t i = 0; ok && i < beaconTimesUs.size(); ++i) {
        char line[128];
#ifdef _WIN32
        const int length = sprintf_s(line, sizeof(line),
            "    <Marker Version=\"100\" ClassName=\"BCN\" Name=\"Lap%lu\" Time=\"%I64d\" />\n",
            static_cast<unsigned long>(i + 1), static_cast<int64_t>(beaconTimesUs[i]));
#else
        const int length = snprintf(line, sizeof(line),
            "    <Marker Version=\"100\" ClassName=\"BCN\" Name=\"Lap%lu\" Time=\"%lld\" />\n",
            static_cast<unsigned long>(i + 1), static_cast<long long>(beaconTimesUs[i]));
#endif
        ok = length > 0 && static_cast<size_t>(length) < sizeof(line) &&
             std::fwrite(line, 1, static_cast<size_t>(length), fp) == static_cast<size_t>(length);
    }

    const char footer[] = "  </MarkerGroup></MarkerBlock></Layer></Layers></LDXFile>\n";
    if (ok)
        ok = std::fwrite(footer, 1, sizeof(footer) - 1, fp) == sizeof(footer) - 1;
    const int closeResult = std::fclose(fp);
    return ok && closeResult == 0;
}

bool EnsurePathExists(const std::string& dirPath) {
#ifdef _WIN32
    if (dirPath.empty())
        return false;
    // Create each intermediate directory segment (_mkdir fails on existing dirs — that's fine).
    for (size_t i = 1; i < dirPath.size(); ++i) {
        if (dirPath[i] == '\\' || dirPath[i] == '/') {
            std::string sub = dirPath.substr(0, i);
            _mkdir(sub.c_str());   // ignore result: existing directories are OK
        }
    }
    // The final segment decides success: created now, or already present (EEXIST).
    const int result = _mkdir(dirPath.c_str());
    return result == 0 || errno == EEXIST;
#else
    return false;   // non-Windows not supported
#endif
}
