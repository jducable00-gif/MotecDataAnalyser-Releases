#pragma once
// LdEncoder — writes MoTeC ADL-compatible binary .ld files and XML .ldx beacon companions.

#include <string>
#include <vector>
#include <cstdint>

struct LdChannelData {
    std::string name;              // channel label, max 31 chars (NUL-terminated)
    std::string unit;              // unit string, max 11 chars (e.g. "km/h", "%")
    int frequencyHz = 60;          // sample rate hint (>0), stored as I16 in block header
    std::vector<float> values;     // float32 LE samples

    bool valid() const { return !name.empty() && !values.empty(); }
};

struct LdExportOptions {
    std::string driverName;        // max 63 chars, written at file offset 0x9E
    std::string vehicleName;       // max 63 chars, written at file offset 0xDE
    std::string trackName;         // max 63 chars, written at file offset 0x15E
};

// Writes a binary .ld file. Returns true on success.
bool WriteLdFile(const std::string& path, const LdExportOptions& opts,
                 const std::vector<LdChannelData>& channels);

// Writes the companion .ldx XML with session-relative beacon times in microseconds.
// Returns false if the file could not be fully written.
bool WriteLdxBeacons(const std::string& ldxPath, const std::vector<int64_t>& beaconTimesUs);

// Creates all intermediate directories of dirPath if they don't exist. No-op on failure.
// Returns true if directory was created or already existed, false otherwise.
bool EnsurePathExists(const std::string& dirPath);
