//---------------------------------------------------------------------------
// MotecToCSV.cpp - Decodage du format binaire LD MoTeC.
//
// Lit le fichier .ld (enchainement de blocs pointes par l'en-tete), extrait
// chaque canal (nom, unite, frequence, valeurs) et les marqueurs de balises
// depuis le fichier .ldx.
//---------------------------------------------------------------------------

#pragma hdrstop

#include "MotecToCSV.h"
//---------------------------------------------------------------------------
#pragma package(smart_init)
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

unsigned short ReadU16(const std::vector<unsigned char>& data, size_t offset)
{
    return (unsigned short)(data[offset] | (data[offset + 1] << 8));
}

short ReadI16(const std::vector<unsigned char>& data, size_t offset)
{
    return (short)ReadU16(data, offset);
}

unsigned long ReadU32(const std::vector<unsigned char>& data, size_t offset)
{
    return (unsigned long)data[offset] |
        ((unsigned long)data[offset + 1] << 8) |
        ((unsigned long)data[offset + 2] << 16) |
        ((unsigned long)data[offset + 3] << 24);
}

std::string ReadText(const std::vector<unsigned char>& data, size_t offset, size_t length)
{
    std::string result;
    for (size_t index = 0; index < length && offset + index < data.size(); ++index)
    {
        if (data[offset + index] == 0)
            break;
        result += (char)data[offset + index];
    }
    return result;
}

namespace {

// P1-9: the .ldx Time attribute is microseconds - verified across the whole
// sample corpus (Time="1.37550000000000000e+08" is 137.55 s, which matches the
// first lap crossing of that session). Because the unit is only implied, a
// document that ever changes it, or a Time= attribute that means something
// else, must not silently become a lap boundary. The window below is what
// turns "implausible" into "dropped".
const double kMicrosecondsPerSecond = 1000000.0;
const double kMaxSessionSeconds = 24.0 * 3600.0;   // no session runs longer
const double kMinMarkerGapSeconds = 1.0;           // shorter than any race lap
const double kMaxMarkerGapSeconds = 3600.0;        // a gap this wide is not a lap

// Returns the value of attribute `name` inside the tag spanning [start, tagEnd],
// or an empty string when the attribute is absent. The character preceding the
// attribute must be whitespace so that e.g. "Name=" does not match "ClassName=".
std::string readTagAttribute(const std::string& xml, size_t start, size_t tagEnd,
                             const std::string& name)
{
    const std::string needle = name + "=\"";
    size_t at = start;
    while ((at = xml.find(needle, at)) != std::string::npos && at <= tagEnd) {
        const bool nameStartsClean = (at == start) ||
            xml[at - 1] == ' ' || xml[at - 1] == '\t' ||
            xml[at - 1] == '\r' || xml[at - 1] == '\n';
        if (nameStartsClean) {
            const size_t valueStart = at + needle.size();
            const size_t valueEnd = xml.find('"', valueStart);
            if (valueEnd == std::string::npos || valueEnd > tagEnd)
                return std::string();
            return xml.substr(valueStart, valueEnd - valueStart);
        }
        at += needle.size();
    }
    return std::string();
}

bool isTagNameDelimiter(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '>';
}

} // namespace

std::vector<double> ReadBeaconMarkers(const std::string& inputFile)
{
    // Companion XML is <stem>.ldx regardless of whether the input was .ld or .ldx.
    std::string ldxPath;
    const size_t dot = inputFile.find_last_of('.');
    if (dot != std::string::npos && inputFile.compare(dot, 3, ".ld") == 0) {
        // Input is a .ld file â†’ append 'x' to get .ldx
        ldxPath = inputFile + "x";
    } else if (dot != std::string::npos) {
        // Input has some other extension (e.g. .ldx) â†’ replace with .ldx
        ldxPath = inputFile.substr(0, dot) + ".ldx";
    } else {
        // No extension: assume bare stem
        ldxPath = inputFile + ".ldx";
    }

    std::ifstream ldx(ldxPath.c_str());
    std::vector<double> markers;
    if (!ldx)
        return markers;

    std::string xml((std::istreambuf_iterator<char>(ldx)), std::istreambuf_iterator<char>());

    // Extents of every <MarkerGroup Name="Beacons"> element. A marker counts as
    // a beacon when its ClassName is BCN *or* when it sits inside one of these,
    // so a MoTeC version that stops labelling the class still works.
    std::vector<std::pair<size_t, size_t> > beaconGroups;
    {
        size_t at = 0;
        while ((at = xml.find("<MarkerGroup", at)) != std::string::npos) {
            const size_t tagEnd = xml.find('>', at);
            if (tagEnd == std::string::npos)
                break;
            const std::string group = readTagAttribute(xml, at, tagEnd, "Name");
            const size_t close = xml.find("</MarkerGroup>", tagEnd);
            const size_t extentEnd = (close == std::string::npos) ? xml.size() : close;
            if (group == "Beacons")
                beaconGroups.push_back(std::make_pair(at, extentEnd));
            at = tagEnd + 1;
        }
    }

    // Scan <Marker ...> elements only. Blindly matching every Time= attribute
    // (the old behaviour) worked purely because Marker happened to be the only
    // element carrying one, which is not a contract MoTeC publishes.
    size_t position = 0;
    while ((position = xml.find("<Marker", position)) != std::string::npos)
    {
        position += 7;
        if (position < xml.size() && !isTagNameDelimiter(xml[position]))
            continue;   // <MarkerGroup, <MarkerBlock, ...
        const size_t tagEnd = xml.find('>', position);
        if (tagEnd == std::string::npos)
            break;
        // A self-closing tag ends at "/>"; the '>' above is still the tag end.
        const bool insideBeaconGroup =
            std::any_of(beaconGroups.begin(), beaconGroups.end(),
                        [position](const std::pair<size_t, size_t>& extent) {
                            return position >= extent.first && position <= extent.second;
                        });
        const std::string className = readTagAttribute(xml, position, tagEnd, "ClassName");
        const bool isBeacon = insideBeaconGroup || className == "BCN";
        if (!isBeacon)
            continue;

        const std::string rawTime = readTagAttribute(xml, position, tagEnd, "Time");
        position = tagEnd + 1;
        if (rawTime.empty())
            continue;

        // The whole attribute must be a number; a trailing unit or stray text
        // means we do not understand the document.
        char* end = NULL;
        const double raw = std::strtod(rawTime.c_str(), &end);
        if (end != rawTime.c_str() + rawTime.size() || !std::isfinite(raw))
            continue;

        const double seconds = raw / kMicrosecondsPerSecond;
        if (seconds < 0.0 || seconds > kMaxSessionSeconds)
            continue;
        markers.push_back(seconds);
    }

    // Sort before applying the gap test so a .ldx whose markers are not in
    // document order is still handled, then drop markers whose spacing cannot
    // be a lap.
    std::sort(markers.begin(), markers.end());
    std::vector<double> kept;
    kept.reserve(markers.size());
    for (size_t i = 0; i < markers.size(); ++i) {
        if (!kept.empty()) {
            const double gap = markers[i] - kept.back();
            if (gap < kMinMarkerGapSeconds || gap > kMaxMarkerGapSeconds)
                continue;
        }
        kept.push_back(markers[i]);
    }
    return kept;
}

// Reads a NUL-terminated text field from the LD header (fixed offsets).
static std::string readHeaderField(const std::vector<unsigned char>& data, size_t offset, size_t length) {
    std::string result;
    for (size_t i = 0; i < length && offset + i < data.size(); ++i) {
        unsigned char c = data[offset + i];
        if (c == 0) break;
        result.push_back(static_cast<char>(c));
    }
    return result;
}

bool DecodeMotecLd(const std::string& inputFile,
                   std::vector<MotecColumnInfo>& columns,
                   std::vector<double>& beaconMarkers,
                   std::string& errorMessage,
                   ExportProgressCallback progressCallback)
{
    errorMessage.clear();
    if (progressCallback)
        progressCallback(0);

    std::ifstream input(inputFile.c_str(), std::ios::binary);
    if (!input)
    {
        errorMessage = "Could not open the selected LD file.";
        return false;
    }

    std::vector<unsigned char> data((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (data.size() < 1636)
    {
        errorMessage = "The LD file is too small or has an unsupported format.";
        return false;
    }

    // Session metadata lives at fixed header offsets. Read it once here so
    // callers (parseMotecLd) no longer need to re-open and buffer the whole file.
    const std::string headerDriver  = readHeaderField(data, 158, 64);
    const std::string headerVehicle = readHeaderField(data, 222, 128);
    const std::string headerTrack   = readHeaderField(data, 350, 128);

    unsigned long headerStart = ReadU32(data, 8);
    std::vector<unsigned long> dataPointers;
    std::vector<unsigned long> blocks;
    std::vector<unsigned long> visited;
    bool hasIncompleteData = false;
    unsigned long block = headerStart;
    while (block != 0 && block < data.size() && data.size() - block >= 24 &&
        std::find(visited.begin(), visited.end(), block) == visited.end())
    {
        visited.push_back(block);
        blocks.push_back(block);
        unsigned long nextBlock = ReadU32(data, block + 4);
        unsigned long dataStart = ReadU32(data, block + 8);
        if (dataStart != 0 && dataStart < data.size())
            dataPointers.push_back(dataStart);
        else if (dataStart != 0)
            hasIncompleteData = true;
        block = nextBlock;
    }

    columns.clear();
    // Widest fixed-offset numeric field read from a block header below is
    // decimalShift at start+30 (2 bytes). The link-list walk above only
    // guarantees 24 bytes, so a file truncated mid-header would read past the
    // end here. ReadText() clamps itself, so only the numeric reads need this.
    const size_t kBlockHeaderBytes = 32;
    for (size_t index = 0; index < blocks.size(); ++index)
    {
        unsigned long start = blocks[index];
        if (start + kBlockHeaderBytes > data.size())
            continue;
        unsigned long dataStart = ReadU32(data, start + 8);
        unsigned long count = ReadU32(data, start + 12);
        unsigned short type = ReadU16(data, start + 18);
        unsigned short entrySize = ReadU16(data, start + 20);
        int frequency = ReadI16(data, start + 22);
        int decimalShift = ReadI16(data, start + 30);
        if (dataStart >= data.size() || count == 0 || frequency <= 0 ||
            (entrySize != 2 && entrySize != 4))
            continue;

        unsigned long available = (unsigned long)data.size() - dataStart;
        unsigned long maxCount = available / entrySize;
        if (count > maxCount)
            count = maxCount;

        MotecColumnInfo column;
        column.name = ReadText(data, start + 32, 32);
        column.unit = ReadText(data, start + 72, 8);
        column.frequency = frequency;
        column.decimalShift = decimalShift;
        column.type = type;
        column.values.reserve(count);
        double divisor = (type != 7) ? std::pow(10.0, decimalShift) : 1.0;
        // Throttle progress: ~20 updates per channel instead of one per sample
        // (per-sample VCL UI updates froze the window on large EVO sessions).
        const std::size_t progressStep = std::max<std::size_t>(1, static_cast<std::size_t>(count) / 20);
        for (unsigned long sample = 0; sample < count; ++sample)
        {
            size_t offset = dataStart + sample * entrySize;
            double value;
            if (entrySize == 2)
                value = ReadI16(data, offset);
            else if (type == 7)
            {
                float floatValue;
                std::memcpy(&floatValue, &data[offset], sizeof(floatValue));
                value = floatValue;
            }
            else
                value = (long)(ReadU32(data, offset));

            if (type != 7)
                value /= divisor;
            column.values.push_back(value);
            if (progressCallback && ((sample + 1) % progressStep == 0))
            {
                int percent = static_cast<int>(((index + (double)(sample + 1) / count)
                                / std::max<size_t>(1, blocks.size())) * 50.0);
                if (percent >= 0 && percent <= 50)
                    progressCallback(percent);
            }
        }
        // End-of-block update so the bar never stalls between channels.
        if (progressCallback)
        {
            int percent = static_cast<int>(((index + 1.0) / std::max<size_t>(1, blocks.size())) * 50.0);
            if (percent >= 0 && percent <= 50)
                progressCallback(percent);
        }
        // Every decoded column carries the session metadata (first non-empty
        // column is the one parseMotecLd reads it from).
        column.driverName  = headerDriver;
        column.vehicleName = headerVehicle;
        column.trackName   = headerTrack;
        columns.push_back(column);
    }

    if (columns.empty())
    {
        std::ostringstream details;
        details << (hasIncompleteData ? "The LD file appears to be incomplete or truncated. " :
                        "No supported channels were found in the LD file. ")
                << "Size=" << data.size()
                << ", Header=" << headerStart
                << ", Blocks=" << blocks.size();
        errorMessage = details.str();
        return false;
    }

    beaconMarkers = ReadBeaconMarkers(inputFile);
    return true;
}

