//---------------------------------------------------------------------------
// test_lap_boundaries.cpp - Regression harness for the P1-8 lap-boundary
// fallback in parseMotecLd().
//
// Before P1-8 lap boundaries came only from the companion .ldx marker file, so
// a bare .ld collapsed into a single lap. The fallback derives them from the
// recorded "Lap Number" channel, or from the beacon channel gated on the AMS2
// beacon identity (BR2 Beacon Number == 1 is start/finish; 2 and 3 are sectors).
//
// Build (from scripts\):
//   call "C:\Program Files (x86)\Embarcadero\Studio\23.0\bin\rsvars.bat"
//   bcc32c -I.. -o test_lap_boundaries.exe ..\analyze_motec_setup.cpp ..\MotecToCSV.cpp
//     ..\RuleConfig.cpp ..\LapReportGenerator.cpp ..\VehicleDb.cpp ..\ReleaseInfo.cpp
//     ..\VehicleDbData_A_F.cpp ..\VehicleDbData_F_M.cpp ..\VehicleDbData_M_S.cpp
//     ..\VehicleDbData_S_V.cpp test_lap_boundaries.cpp rtl.lib vcl.lib cp32mt.lib
//
// Usage:  test_lap_boundaries        (no arguments, no sample files needed)
//---------------------------------------------------------------------------

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "MotecSetupAnalyzer.h"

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

const unsigned short kEntrySize = 4;
const int kFrequency = 10;          // Hz, every channel in the synthetic files
const unsigned long kNumSamples = 3000;   // 300 s of data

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

struct SyntheticChannel {
    std::string name;
    std::vector<double> values;
};

// Writes an LD file whose channels carry the given (integer) sample streams.
// Sample data is laid out first, then the block chain, so every block header
// has its full 32+ bytes available.
bool writeLd(const std::string& path, const std::vector<SyntheticChannel>& chans)
{
    unsigned long dataTotal = 0;
    for (size_t i = 0; i < chans.size(); ++i)
        dataTotal += (unsigned long)chans[i].values.size() * kEntrySize;

    const unsigned long dataStart = 1024;
    const unsigned long blockStart = dataStart + dataTotal;
    const size_t bytes = blockStart + 128 * chans.size();
    std::vector<unsigned char> buf(bytes, 0);
    putU32(buf, 8, blockStart);

    unsigned long offset = dataStart;
    for (size_t i = 0; i < chans.size(); ++i) {
        const unsigned long blk = blockStart + 128 * (unsigned long)i;
        putU32(buf, blk + 4,
               (i + 1 < chans.size()) ? blk + 128 : 0u);   // next block
        putU32(buf, blk + 8, offset);                      // sample data offset
        putU32(buf, blk + 12, (unsigned long)chans[i].values.size());
        putU16(buf, blk + 18, 0);                          // type
        putU16(buf, blk + 20, kEntrySize);
        putU16(buf, blk + 22, (unsigned short)kFrequency);
        putU16(buf, blk + 30, 0);                          // decimal shift
        for (size_t c = 0; c < chans[i].name.size() && c < 31; ++c)
            buf[blk + 32 + c] = (unsigned char)chans[i].name[c];

        for (size_t s = 0; s < chans[i].values.size(); ++s)
            putU32(buf, offset + (unsigned long)s * kEntrySize,
                   (unsigned long)chans[i].values[s]);
        offset += (unsigned long)chans[i].values.size() * kEntrySize;
    }

    FILE* f = nullptr;
    fopen_s(&f, path.c_str(), "wb");
    if (!f)
        return false;
    const size_t written = fwrite(buf.data(), 1, buf.size(), f);
    fclose(f);
    return written == buf.size();
}

bool writeText(const std::string& path, const std::string& text)
{
    FILE* f = nullptr;
    fopen_s(&f, path.c_str(), "wb");
    if (!f)
        return false;
    const size_t written = fwrite(text.data(), 1, text.size(), f);
    fclose(f);
    return written == text.size();
}

std::vector<double> rampLapNumber(unsigned long step)
{
    std::vector<double> v(kNumSamples, 0.0);
    for (unsigned long i = 0; i < kNumSamples; ++i)
        v[i] = (double)(i / step);
    return v;
}

// Beacon pulses at the given sample indices; identity[i] is the BR2 value there.
std::vector<double> pulses(const std::vector<unsigned long>& at)
{
    std::vector<double> v(kNumSamples, 0.0);
    for (size_t k = 0; k < at.size(); ++k)
        if (at[k] < kNumSamples) v[at[k]] = 1.0;
    return v;
}

bool parse(const std::string& path, std::vector<LapStats>& laps, std::string& err)
{
    laps.clear();
    err.clear();
    return parseMotecLd(path, laps, err, NULL, ChannelProfile::AMS2);
}

// A speed channel so every file has at least one aggregatable column.
SyntheticChannel speedChannel()
{
    SyntheticChannel c;
    c.name = "SPEED";
    c.values.assign(kNumSamples, 150.0);
    return c;
}

// 1. The .ldx markers must still win: the lap counter here steps every 10 s,
//    which would give 30 laps if the fallback were consulted.
void testLdxMarkersStillWin()
{
    const std::string stem = "lap_bnd_ldx";
    std::vector<SyntheticChannel> chans;
    chans.push_back(speedChannel());
    SyntheticChannel lapNum;
    lapNum.name = "Lap Number";
    lapNum.values = rampLapNumber(100);   // boundary every 10 s
    chans.push_back(lapNum);
    if (!writeLd(stem + ".ld", chans)) {
        std::printf("FAIL: cannot write %s.ld\n", stem.c_str());
        ++g_failures;
        return;
    }
    // Times are microseconds, matching the real Motec .ldx layout.
    const std::string xml =
        "<LapDetail><MarkerGroup Name=\"Beacons\" Index=\"5\">"
        "<Marker Version=\"100\" ClassName=\"BCN\" Name=\"Manual.1\" Flags=\"77\" "
        "Time=\"1.00000000000000000e+08\"/>"
        "<Marker Version=\"100\" ClassName=\"BCN\" Name=\"Manual.2\" Flags=\"77\" "
        "Time=\"2.00000000000000000e+08\"/>"
        "</MarkerGroup></LapDetail>";
    if (!writeText(stem + ".ldx", xml)) {
        std::printf("FAIL: cannot write %s.ldx\n", stem.c_str());
        ++g_failures;
        return;
    }

    std::vector<LapStats> laps;
    std::string err;
    const bool ok = parse(stem + ".ld", laps, err);
    CHECK(ok);
    CHECK(laps.size() == 3);
    std::remove((stem + ".ld").c_str());
    std::remove((stem + ".ldx").c_str());
}

// 2. No .ldx: the lap counter drives the boundaries.
void testLapNumberFallback()
{
    const std::string stem = "lap_bnd_number";
    std::vector<SyntheticChannel> chans;
    chans.push_back(speedChannel());
    SyntheticChannel lapNum;
    lapNum.name = "Lap Number";
    lapNum.values = rampLapNumber(1000);   // boundaries at t=100 and t=200
    chans.push_back(lapNum);
    CHECK(writeLd(stem + ".ld", chans));

    std::vector<LapStats> laps;
    std::string err;
    const bool ok = parse(stem + ".ld", laps, err);
    CHECK(ok);
    CHECK(laps.size() == 3);
    if (laps.size() == 3) {
        CHECK(std::abs(laps[0].startTime - 0.0) < 0.2);
        CHECK(std::abs(laps[1].startTime - 100.0) < 0.2);
        CHECK(std::abs(laps[2].startTime - 200.0) < 0.2);
        CHECK(laps[0].lapNumber == 1);
        CHECK(laps[2].lapNumber == 3);
    }
    std::remove((stem + ".ld").c_str());
}

// 3. A flat lap counter must not invent boundaries.
void testConstantLapNumber()
{
    const std::string stem = "lap_bnd_flat";
    std::vector<SyntheticChannel> chans;
    chans.push_back(speedChannel());
    SyntheticChannel lapNum;
    lapNum.name = "Lap Number";
    lapNum.values.assign(kNumSamples, 1.0);
    chans.push_back(lapNum);
    CHECK(writeLd(stem + ".ld", chans));

    std::vector<LapStats> laps;
    std::string err;
    const bool ok = parse(stem + ".ld", laps, err);
    CHECK(ok);
    CHECK(laps.size() == 1);
    std::remove((stem + ".ld").c_str());
}

// 4. Beacon + identity: only the BR2 == 1 pulses end a lap, the sector pulses
//    must be ignored even though they are further apart than the gate.
void testBeaconIdentityGate()
{
    const std::string stem = "lap_bnd_beacon_id";
    std::vector<SyntheticChannel> chans;
    chans.push_back(speedChannel());
    SyntheticChannel beacon;
    beacon.name = "Beacon";
    // t=33.3 (id 2), t=66.6 (id 3), t=100 (id 1), t=133.3 (id 2),
    // t=166.6 (id 3), t=200 (id 1)
    beacon.values = pulses(std::vector<unsigned long>{333, 666, 1000, 1333, 1666, 2000});
    chans.push_back(beacon);
    SyntheticChannel identity;
    identity.name = "BR2 Beacon Number";
    identity.values.assign(kNumSamples, 0.0);
    identity.values[333] = 2.0;
    identity.values[666] = 3.0;
    identity.values[1000] = 1.0;
    identity.values[1333] = 2.0;
    identity.values[1666] = 3.0;
    identity.values[2000] = 1.0;
    chans.push_back(identity);
    CHECK(writeLd(stem + ".ld", chans));

    std::vector<LapStats> laps;
    std::string err;
    const bool ok = parse(stem + ".ld", laps, err);
    CHECK(ok);
    CHECK(laps.size() == 3);
    if (laps.size() == 3) {
        CHECK(std::abs(laps[1].startTime - 100.0) < 0.2);
        CHECK(std::abs(laps[2].startTime - 200.0) < 0.2);
    }
    std::remove((stem + ".ld").c_str());
}

// 5. Beacon with no identity column: the minimum-lap-duration gate is the only
//    thing keeping the sector pulses from fragmenting the file.
void testBeaconDurationGate()
{
    const std::string stem = "lap_bnd_beacon_gate";
    std::vector<SyntheticChannel> chans;
    chans.push_back(speedChannel());
    SyntheticChannel beacon;
    beacon.name = "Beacon";
    // One pulse every 20 s: 15 pulses, but a 30 s gate keeps every second one.
    std::vector<unsigned long> at;
    for (unsigned long s = 200; s < kNumSamples; s += 200)
        at.push_back(s);
    beacon.values = pulses(at);
    chans.push_back(beacon);
    CHECK(writeLd(stem + ".ld", chans));

    const double saved = g_thresholds.minLapDurationSec;
    g_thresholds.minLapDurationSec = 30.0;
    std::vector<LapStats> laps;
    std::string err;
    const bool ok = parse(stem + ".ld", laps, err);
    CHECK(ok);
    CHECK(at.size() == 14);
    CHECK(laps.size() < at.size());          // gate suppressed pulses
    CHECK(laps.size() == 8);                 // t=20,60,...,260 -> 7 boundaries
    g_thresholds.minLapDurationSec = saved;
    std::remove((stem + ".ld").c_str());
}

// 6. No boundary signal of any kind: one lap, and the file still parses.
void testNoBoundarySignal()
{
    const std::string stem = "lap_bnd_none";
    std::vector<SyntheticChannel> chans;
    chans.push_back(speedChannel());
    CHECK(writeLd(stem + ".ld", chans));

    std::vector<LapStats> laps;
    std::string err;
    const bool ok = parse(stem + ".ld", laps, err);
    CHECK(ok);
    CHECK(laps.size() == 1);
    std::remove((stem + ".ld").c_str());
}

} // namespace

int main()
{
    testLdxMarkersStillWin();
    testLapNumberFallback();
    testConstantLapNumber();
    testBeaconIdentityGate();
    testBeaconDurationGate();
    testNoBoundarySignal();

    std::printf("lap_boundaries: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
