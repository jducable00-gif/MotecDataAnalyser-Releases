//---------------------------------------------------------------------------
// test_ld_bounds.cpp - Regression harness for DecodeMotecLd buffer bounds.
//
// Builds synthetic LD buffers in memory, writes them to temp files and decodes
// them. The interesting cases are files truncated in the middle of a block
// header: the link-list walk only guarantees 24 bytes per block, while the
// column loop reads the decimalShift field at start+30. Before the P0-3 guard
// those reads ran past the end of the buffer.
//
// Build (from scripts\):
//   call "C:\Program Files (x86)\Embarcadero\Studio\23.0\bin\rsvars.bat"
//   bcc32c -I.. -o test_ld_bounds.exe ..\MotecToCSV.cpp test_ld_bounds.cpp rtl.lib cp32mt.lib
//
// Usage:  test_ld_bounds        (no arguments, no sample files needed)
//---------------------------------------------------------------------------

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "MotecToCSV.h"

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            ++g_failures;                                                    \
            std::printf("FAIL [%s:%d] %s\n", __FILE__, __LINE__, #cond);     \
        }                                                                    \
    } while (0)

namespace {

const unsigned long kBlockStart  = 2048;
// Sample data deliberately sits *before* the block chain so that truncating
// the tail of the file (which is what the tests below do) leaves it intact.
const unsigned long kDataStart   = 1024;
const unsigned long kNumSamples  = 10;
const unsigned short kEntrySize  = 4;

void putU16(std::vector<unsigned char>& b, size_t off, unsigned short v)
{
    b[off] = (unsigned char)(v & 0xFF);
    b[off + 1] = (unsigned char)((v >> 8) & 0xFF);
}

void putU32(std::vector<unsigned char>& b, size_t off, unsigned long v)
{
    b[off]     = (unsigned char)(v & 0xFF);
    b[off + 1] = (unsigned char)((v >> 8) & 0xFF);
    b[off + 2] = (unsigned char)((v >> 16) & 0xFF);
    b[off + 3] = (unsigned char)((v >> 24) & 0xFF);
}

// One complete, decodable channel: header + block header + kNumSamples values.
std::vector<unsigned char> buildValid()
{
    const size_t bytes = kBlockStart + 64 + kNumSamples * kEntrySize;
    std::vector<unsigned char> buf(bytes, 0);
    putU32(buf, 8, kBlockStart);

    const unsigned long blk = kBlockStart;
    putU32(buf, blk + 4, 0);                 // next block: end of list
    putU32(buf, blk + 8, kDataStart);        // sample data offset
    putU32(buf, blk + 12, kNumSamples);      // sample count
    putU16(buf, blk + 18, 0);                // type
    putU16(buf, blk + 20, kEntrySize);       // entry size
    putU16(buf, blk + 22, 100);              // frequency (read as i16)
    putU16(buf, blk + 30, 0);                // decimal shift (read as i16)
    const char* name = "SPEED";
    for (size_t i = 0; name[i] != '\0'; ++i)
        buf[blk + 32 + i] = (unsigned char)name[i];

    for (unsigned long i = 0; i < kNumSamples; ++i)
        putU32(buf, kDataStart + i * kEntrySize, (unsigned long)(100 + i));
    return buf;
}

// Same file, but the last block header is cut short: total size leaves only
// `headerBytesAvailable` bytes of the block header (24..31 range is the
// dangerous one - the walk admits the block, the column loop needs 32).
std::vector<unsigned char> buildTruncated(size_t headerBytesAvailable)
{
    std::vector<unsigned char> buf = buildValid();
    const size_t keep = kBlockStart + headerBytesAvailable;
    buf.resize(keep);
    return buf;
}

// Chain of three blocks where the third one is truncated mid-header.
std::vector<unsigned char> buildThirdBlockTruncated(size_t headerBytesAvailable)
{
    const size_t bytes = kBlockStart + 768 + kNumSamples * kEntrySize;
    std::vector<unsigned char> buf(bytes, 0);
    putU32(buf, 8, kBlockStart);

    const unsigned long blk2 = kBlockStart + 256;
    const unsigned long blk3 = kBlockStart + 512;
    putU32(buf, kBlockStart + 4, blk2);
    putU32(buf, blk2 + 4, blk3);
    for (unsigned long blk = kBlockStart; blk <= blk2; blk += 256) {
        putU32(buf, blk + 8, kDataStart);
        putU32(buf, blk + 12, kNumSamples);
        putU16(buf, blk + 18, 0);
        putU16(buf, blk + 20, kEntrySize);
        putU16(buf, blk + 22, 100);
        putU16(buf, blk + 30, 0);
    }
    buf.resize(blk3 + headerBytesAvailable);
    return buf;
}

// Corrupt link pointer: the walk must not wrap block+24 around the 32-bit
// unsigned type and accept an offset far past the end of the buffer.
std::vector<unsigned char> buildCorruptNextBlock()
{
    std::vector<unsigned char> buf = buildValid();
    putU32(buf, kBlockStart + 4, 0xFFFFFFFFUL);
    return buf;
}

bool writeTemp(const std::string& path, const std::vector<unsigned char>& buf)
{
    FILE* f = nullptr;
    fopen_s(&f, path.c_str(), "wb");
    if (!f)
        return false;
    const size_t written = fwrite(buf.data(), 1, buf.size(), f);
    fclose(f);
    return written == buf.size();
}

bool decode(const std::string& path, std::vector<MotecColumnInfo>& cols,
            std::string& err)
{
    std::vector<double> markers;
    cols.clear();
    err.clear();
    return DecodeMotecLd(path, cols, markers, err);
}

void testValidFile()
{
    const std::string path = "ld_bounds_valid.ld";
    const std::vector<unsigned char> buf = buildValid();
    if (!writeTemp(path, buf)) {
        std::printf("FAIL: cannot write %s\n", path.c_str());
        ++g_failures;
        return;
    }
    std::vector<MotecColumnInfo> cols;
    std::string err;
    const bool ok = decode(path, cols, err);
    CHECK(ok);
    CHECK(cols.size() == 1);
    if (!cols.empty()) {
        CHECK(cols[0].name == "SPEED");
        CHECK(cols[0].values.size() == kNumSamples);
        CHECK(!cols[0].values.empty() && cols[0].values[0] == 100.0);
    }
    std::remove(path.c_str());
}

void testTruncatedHeaders()
{
    // 24 is excluded by the walk guard; 25..31 used to read decimalShift OOB;
    // 32 is the first size where the whole header is present.
    for (size_t avail = 24; avail <= 32; ++avail) {
        std::string path = "ld_bounds_trunc.ld";
        if (!writeTemp(path, buildTruncated(avail))) {
            std::printf("FAIL: cannot write %s (avail=%zu)\n", path.c_str(), avail);
            ++g_failures;
            continue;
        }
        std::vector<MotecColumnInfo> cols;
        std::string err;
        const bool ok = decode(path, cols, err);
        if (avail < 32) {
            // Header incomplete: the only block is unusable, so the decoder
            // must report failure rather than read past the buffer.
            CHECK(!ok);
            CHECK(cols.empty());
        } else {
            CHECK(ok);
            CHECK(cols.size() == 1);
        }
        std::remove(path.c_str());
    }
}

void testThirdBlockTruncated()
{
    // The two intact channels must still decode; the truncated tail is dropped.
    std::string path = "ld_bounds_partial.ld";
    if (!writeTemp(path, buildThirdBlockTruncated(28))) {
        std::printf("FAIL: cannot write %s\n", path.c_str());
        ++g_failures;
        return;
    }
    std::vector<MotecColumnInfo> cols;
    std::string err;
    const bool ok = decode(path, cols, err);
    CHECK(ok);
    CHECK(cols.size() == 2);
    std::remove(path.c_str());
}

void testCorruptNextBlock()
{
    std::string path = "ld_bounds_corrupt.ld";
    if (!writeTemp(path, buildCorruptNextBlock())) {
        std::printf("FAIL: cannot write %s\n", path.c_str());
        ++g_failures;
        return;
    }
    std::vector<MotecColumnInfo> cols;
    std::string err;
    const bool ok = decode(path, cols, err);
    CHECK(ok);                       // first channel still decodes
    CHECK(cols.size() == 1);         // bogus link is rejected, not followed
    std::remove(path.c_str());
}

} // namespace

int main()
{
    testValidFile();
    testTruncatedHeaders();
    testThirdBlockTruncated();
    testCorruptNextBlock();

    std::printf("ld_bounds: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
