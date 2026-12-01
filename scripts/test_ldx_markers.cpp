//---------------------------------------------------------------------------
// test_ldx_markers.cpp - Regression harness for LDX beacon read/write behavior.
//
// The old scan did xml.find("Time=\"") over the whole document and divided
// every hit by 1e6. It worked only because <Marker> happened to be the sole
// element carrying a Time= attribute, and it accepted any number the file
// contained. The parser now anchors on the beacon marker element, requires the
// attribute to be a complete number, and rejects implausible spacings.
//
// Build (from scripts\):
//   call "C:\Program Files (x86)\Embarcadero\Studio\23.0\bin\rsvars.bat"
//   bcc32c -I.. -o test_ldx_markers.exe ..\MotecToCSV.cpp ..\LdEncoder.cpp test_ldx_markers.cpp rtl.lib cp32mt.lib rtle.lib
//
// Usage:  test_ldx_markers        (no arguments, no sample files needed)
//---------------------------------------------------------------------------

#include <cmath>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "LdEncoder.h"
#include "MotecToCSV.h"
#include "SessionRecorder.h"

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

// Writes `body` as <stem>.ldx, reads the markers back through the same path
// rule DecodeMotecLd uses (input name is <stem>.ld), then removes the file.
std::vector<double> readMarkers(const std::string& stem, const std::string& body)
{
    const std::string ldx = stem + ".ldx";
    if (!writeText(ldx, body)) {
        std::printf("FAIL: cannot write %s\n", ldx.c_str());
        ++g_failures;
        return std::vector<double>();
    }
    std::vector<double> markers = ReadBeaconMarkers(stem + ".ld");
    std::remove(ldx.c_str());
    return markers;
}

std::string markerTag(const char* className, const char* time)
{
    return std::string("<Marker Version=\"100\" ClassName=\"") + className +
           "\" Name=\"Manual.1\" Flags=\"77\" Time=\"" + time + "\"/>";
}

std::string wrap(const std::string& markers, const std::string& groupName = "Beacons")
{
    return "<?xml version=\"1.0\"?>\n<LDXFile Version=\"1.6\"><Layers><Layer><MarkerBlock>"
           "<MarkerGroup Name=\"" + groupName + "\" Index=\"5\">" + markers +
           "</MarkerGroup></MarkerBlock></Layer></Layers></LDXFile>";
}

bool nearTime(const std::vector<double>& v, size_t index, double expected)
{
    return index < v.size() && std::abs(v[index] - expected) < 1e-6;
}

unsigned long readU32(const std::vector<unsigned char>& bytes, size_t offset)
{
    if (offset + 4 > bytes.size())
        return 0;
    return static_cast<unsigned long>(bytes[offset]) |
           (static_cast<unsigned long>(bytes[offset + 1]) << 8) |
           (static_cast<unsigned long>(bytes[offset + 2]) << 16) |
           (static_cast<unsigned long>(bytes[offset + 3]) << 24);
}

std::string readField(const std::vector<unsigned char>& bytes, size_t offset, size_t length)
{
    if (offset >= bytes.size())
        return std::string();
    const size_t end = std::min(bytes.size(), offset + length);
    std::string value;
    for (size_t i = offset; i < end && bytes[i] != 0; ++i)
        value.push_back(static_cast<char>(bytes[i]));
    return value;
}

void testLdWriterUsesAdlLayout()
{
    const std::string path = "ld_encoder_roundtrip.ld";
    LdExportOptions options;
    options.driverName = "Test Driver";
    options.vehicleName = "Test Car";
    options.trackName = "Test Track";

    LdChannelData rpm;
    rpm.name = "Engine RPM";
    rpm.unit = "rpm";
    rpm.frequencyHz = 20;
    rpm.values = { 1000.0f, 2500.0f, 5000.0f };
    LdChannelData speed;
    speed.name = "Vehicle_Speed";
    speed.unit = "km/h";
    speed.frequencyHz = 10;
    speed.values = { 0.0f, 72.5f };
    const std::vector<LdChannelData> channels = { rpm, speed };

    CHECK(WriteLdFile(path, options, channels));
    std::ifstream input(path.c_str(), std::ios::binary);
    const std::vector<unsigned char> bytes(
        (std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    CHECK(bytes.size() > 0xB64);
    CHECK(readU32(bytes, 0) == 0x40);
    CHECK(readU32(bytes, 8) == 0xB64);
    CHECK(readU32(bytes, 0x24) == 0x6E2);
    CHECK(readU32(bytes, 0x5DE) == 0x00D20822);
    CHECK(readField(bytes, 0x9E, 64) == options.driverName);
    CHECK(readField(bytes, 0xDE, 64) == options.vehicleName);
    CHECK(readField(bytes, 0x15E, 64) == options.trackName);

    const size_t first = 0xB64;
    const size_t second = first + 124;
    CHECK(readU32(bytes, first) == 0);
    CHECK(readU32(bytes, first + 4) == second);
    CHECK(readU32(bytes, first + 8) == readU32(bytes, 12));
    CHECK(readU32(bytes, first + 12) == rpm.values.size());
    CHECK(bytes[first + 18] == 7 && bytes[first + 19] == 0);
    CHECK(bytes[first + 20] == 4 && bytes[first + 21] == 0);
    CHECK(bytes[first + 22] == rpm.frequencyHz && bytes[first + 23] == 0);
    CHECK(readU32(bytes, second) == first);
    CHECK(readU32(bytes, second + 4) == 0);
    CHECK(readField(bytes, first + 32, 32) == rpm.name);
    CHECK(readField(bytes, first + 72, 12) == rpm.unit);

    std::vector<MotecColumnInfo> decoded;
    std::vector<double> markers;
    std::string error;
    CHECK(DecodeMotecLd(path, decoded, markers, error));
    CHECK(decoded.size() == channels.size());
    CHECK(decoded.size() == 2 && decoded[0].name == rpm.name);
    CHECK(decoded.size() == 2 && decoded[1].name == speed.name);
    CHECK(decoded.size() == 2 && decoded[0].frequency == rpm.frequencyHz);
    CHECK(decoded.size() == 2 && decoded[1].frequency == speed.frequencyHz);
    CHECK(decoded.size() == 2 && decoded[0].values.size() == 3 &&
          nearTime(decoded[0].values, 2, 5000.0));
    CHECK(decoded.size() == 2 && decoded[1].values.size() == 2 &&
          nearTime(decoded[1].values, 1, 72.5));

    input.close();
    std::remove(path.c_str());
}

// 1. The real corpus layout must keep working unchanged.
void testRealCorpusLayout()
{
    std::string body;
    body += markerTag("BCN", "1.37550000000000000e+08");
    body += markerTag("BCN", "2.61634747310000002e+08");
    body += markerTag("BCN", "3.76409985350000024e+08");
    std::vector<double> m = readMarkers("ldx_m_real", wrap(body));
    CHECK(m.size() == 3);
    CHECK(nearTime(m, 0, 137.55));
    CHECK(nearTime(m, 1, 261.63474731));
    CHECK(nearTime(m, 2, 376.40998535));
}

// 2. A Time= attribute on some *other* element must not become a boundary.
void testIgnoresForeignTimeAttribute()
{
    const std::string body =
        "<LDXFile Version=\"1.6\" Time=\"5.00000000000000000e+09\">"
        "<Layers><Layer><MarkerBlock>"
        "<MarkerGroup Name=\"Beacons\" Index=\"5\">" +
        markerTag("BCN", "1.00000000000000000e+08") +
        "</MarkerGroup>"
        "<MarkerGroup Name=\"Notes\" Index=\"6\">" +
        "<Marker Version=\"100\" ClassName=\"NTE\" Name=\"n\" Time=\"2.00000000000000000e+08\"/>"
        "</MarkerGroup>"
        "</MarkerBlock></Layer></Layers></LDXFile>";
    std::vector<double> m = readMarkers("ldx_m_foreign", body);
    CHECK(m.size() == 1);
    CHECK(nearTime(m, 0, 100.0));
}

// 3. Markers outside a Beacons group and not classed BCN are ignored, but a
//    BCN marker sitting outside any group is still accepted.
void testAnchorsOnBeaconGroupOrClass()
{
    const std::string inOtherGroup = wrap(markerTag("SPD", "1.00000000000000000e+08"), "SpeedTrap");
    CHECK(readMarkers("ldx_m_othergrp", inOtherGroup).empty());

    const std::string orphanBcn =
        "<LDXFile><Layers><Layer><MarkerBlock>" +
        markerTag("BCN", "1.00000000000000000e+08") +
        "</MarkerBlock></Layer></Layers></LDXFile>";
    std::vector<double> m = readMarkers("ldx_m_orphan", orphanBcn);
    CHECK(m.size() == 1);
    CHECK(nearTime(m, 0, 100.0));
}

// 4. A marker inside a Beacons group counts even without the BCN class, so a
//    MoTeC build that stops labelling the class does not lose every lap.
void testBeaconGroupWithoutClass()
{
    const std::string body =
        "<LDXFile><Layers><Layer><MarkerBlock>"
        "<MarkerGroup Name=\"Beacons\" Index=\"5\">"
        "<Marker Version=\"100\" Name=\"Manual.1\" Time=\"1.00000000000000000e+08\"/>"
        "<Marker Version=\"100\" Name=\"Manual.2\" Time=\"2.00000000000000000e+08\"/>"
        "</MarkerGroup></MarkerBlock></Layer></Layers></LDXFile>";
    std::vector<double> m = readMarkers("ldx_m_noclass", body);
    CHECK(m.size() == 2);
    CHECK(nearTime(m, 0, 100.0));
    CHECK(nearTime(m, 1, 200.0));
}

// 5. <MarkerGroup> must not be mistaken for <Marker>.
void testTagPrefixNotMatched()
{
    const std::string body =
        "<LDXFile><Layers><Layer>"
        "<MarkerBlock Time=\"9.00000000000000000e+09\"/>"
        "<MarkerGroup Name=\"Beacons\" Index=\"5\" Time=\"8.00000000000000000e+09\">"
        "<Marker Version=\"100\" ClassName=\"BCN\" Name=\"Manual.1\" Time=\"1.00000000000000000e+08\"/>"
        "</MarkerGroup></Layer></Layers></LDXFile>";
    std::vector<double> m = readMarkers("ldx_m_prefix", body);
    CHECK(m.size() == 1);
    CHECK(nearTime(m, 0, 100.0));
}

// 6. Implausible values are dropped rather than trusted.
void testRejectsImplausibleValues()
{
    // Milliseconds instead of microseconds would put the first marker at
    // 100000 s, past the session ceiling.
    CHECK(readMarkers("ldx_m_unit", wrap(markerTag("BCN", "1.00000000000000000e+11"))).empty());
    CHECK(readMarkers("ldx_m_neg", wrap(markerTag("BCN", "-1.00000000000000000e+08"))).empty());
    CHECK(readMarkers("ldx_m_text", wrap(markerTag("BCN", "100s"))).empty());
    CHECK(readMarkers("ldx_m_empty", wrap(markerTag("BCN", ""))).empty());
}

// 7. Spacings that cannot be a lap are dropped, and out-of-order markers are
//    sorted before the spacing test so document order does not matter.
void testRejectsImplausibleGaps()
{
    std::string body;
    body += markerTag("BCN", "1.00000000000000000e+08");   // 100 s  kept
    body += markerTag("BCN", "1.00050000000000000e+08");   // 100.5 s, 0.5 s gap -> dropped
    body += markerTag("BCN", "9.00000000000000000e+09");   // 9000 s, 8900 s gap -> dropped
    body += markerTag("BCN", "2.00000000000000000e+08");   // 200 s, sorted back in -> kept
    std::vector<double> m = readMarkers("ldx_m_gaps", wrap(body));
    CHECK(m.size() == 2);
    CHECK(nearTime(m, 0, 100.0));
    CHECK(nearTime(m, 1, 200.0));
}

// 8. No sidecar at all is not an error - the caller falls back to channels.
void testMissingFileIsEmpty()
{
    std::remove("ldx_m_absent.ldx");
    CHECK(ReadBeaconMarkers("ldx_m_absent.ld").empty());
}

void testWriterRoundTripsBeaconTimes()
{
    const std::string path = "ldx_m_writer.ldx";
    const std::vector<int64_t> times = { 0, 90000000, 185000000 };
    CHECK(WriteLdxBeacons(path, times));

    const std::vector<double> markers = ReadBeaconMarkers("ldx_m_writer.ld");
    CHECK(markers.size() == times.size());
    CHECK(nearTime(markers, 0, 0.0));
    CHECK(nearTime(markers, 1, 90.0));
    CHECK(nearTime(markers, 2, 185.0));
    std::remove(path.c_str());
}

void testRecorderStoresSessionRelativeMicroseconds()
{
    SessionRecorder recorder;
    recorder.enable();
    recorder.recordBeacon(500.0);
    recorder.recordBeacon(590.0);

    CHECK(recorder.beacons().size() == 2);
    CHECK(recorder.beacons()[0] == 0);
    CHECK(recorder.beacons()[1] == 90000000);

    recorder.disable();
    recorder.recordBeacon(680.0);
    CHECK(recorder.beacons().empty());
}

} // namespace

int main()
{
    testLdWriterUsesAdlLayout();
    testRealCorpusLayout();
    testIgnoresForeignTimeAttribute();
    testAnchorsOnBeaconGroupOrClass();
    testBeaconGroupWithoutClass();
    testTagPrefixNotMatched();
    testRejectsImplausibleValues();
    testRejectsImplausibleGaps();
    testMissingFileIsEmpty();
    testWriterRoundTripsBeaconTimes();
    testRecorderStoresSessionRelativeMicroseconds();

    std::printf("ldx_markers: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
