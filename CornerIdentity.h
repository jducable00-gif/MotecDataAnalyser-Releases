//---------------------------------------------------------------------------
// CornerIdentity.h - Stage 2a: corner identity, with no dependencies.
//
// Split out of CornerAnalysis.h because DiagnosticFinding (MotecSetupAnalyzer.h
// section on diagnostic rules) carries a CornerKey, and that point in the
// header is far above where the accumulator-based types are available. These
// types need only <cmath>/<string>/<cstddef>, so they can sit near the top.
//
// Spec: docs/Motec_data_analyser_reflexion/
//         Motec_data_analyser_Stage2_Corner_Behaviour_Lap_Tendency.md, sections 5.2/5.3.1.
//---------------------------------------------------------------------------

#pragma once

#include <cmath>
#include <cstddef>
#include <string>

// ============================================================================
// Corner identity tiers (spec 5.2). Attempted in order; degrade explicitly.
// ============================================================================
enum class CornerTier : unsigned char {
    Geometric = 0,        // XYZ polyline: apex position + arc-length ordering
    EventSequence = 1,    // latG/steer onset sequence + distance-ratio fingerprint
    CharacterBucket = 2   // anonymous Low/Medium/High x Left/Right buckets
};

// Tier 3 buckets; also the aggregation key for lap-level tendency.
enum class CornerClass : unsigned char {
    Unknown = 0,
    LowLeft, LowRight,
    MediumLeft, MediumRight,
    HighLeft, HighRight
};

inline const char* cornerClassName(CornerClass c) {
    switch (c) {
        case CornerClass::LowLeft:      return "LowLeft";
        case CornerClass::LowRight:     return "LowRight";
        case CornerClass::MediumLeft:   return "MediumLeft";
        case CornerClass::MediumRight:  return "MediumRight";
        case CornerClass::HighLeft:     return "HighLeft";
        case CornerClass::HighRight:    return "HighRight";
        default:                        return "Unknown";
    }
}

// True when a *normalised* track id is unusable as a pooling key
// (spec 5.3.1 item 3). A key built from a placeholder silently pools
// unrelated sessions together.
inline bool isPlaceholderTrackId(const std::string& id) {
    static const char* const kPlaceholders[] = {
        "unknown", "unknown_circuit", "unknown_track", "unknown_track_name",
        "n_a", "none", "null", "empty", "default", "test"
    };
    for (std::size_t i = 0; i < sizeof(kPlaceholders) / sizeof(kPlaceholders[0]); ++i)
        if (id == kPlaceholders[i]) return true;
    return false;
}

inline bool isUnusableTrackId(const std::string& trackId) {
    return trackId.empty() || isPlaceholderTrackId(trackId);
}

// Normalises the free-text LapStats::trackName into a pooling key
// (spec 5.3.1 item 1). Deterministic, no data file:
//   - anything in parentheses is dropped ("Silverstone (GP)" -> "silverstone")
//   - every run of non-alphanumeric characters becomes a single '_'
//   - ASCII casefold, then leading/trailing '_' trimmed
//   - placeholders ("Unknown circuit", "N/A", ...) collapse to ""
// Catches "Silverstone GP" vs "Silverstone_GP" but NOT two layouts that
// share a name - that is what deriveLayoutId() is for.
inline std::string normaliseTrackId(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    bool pendingSep = false;
    bool inParens = false;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(name[i]);
        if (c == '(' || c == '[') { inParens = true; continue; }
        if (c == ')' || c == ']') { inParens = false; continue; }
        if (inParens) continue;
        bool alnum = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (alnum) {
            if (pendingSep && !out.empty()) out += '_';
            pendingSep = false;
            out += static_cast<char>((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c);
        } else {
            pendingSep = true;
        }
    }
    if (isPlaceholderTrackId(out)) return std::string();
    return out;
}

// Derives layoutId from geometry rather than from the name (spec 5.3.1 item
// 2): two layouts of one circuit differ in lap length, so a rounded arc
// length plus the start/finish heading distinguishes them without a track
// database. Buckets are deliberately coarse (10 m, 15 deg) because GPS and
// dead-reckoned positions drift between sessions; a too-tight bucket splits
// one layout into two, which is the failure this must avoid.
// Returns "" when either input is not finite - the caller must then degrade
// to a lower tier instead of keying on a meaningless fingerprint.
inline std::string deriveLayoutId(double lapArcLengthM, double startHeadingDeg) {
    if (!std::isfinite(lapArcLengthM) || !std::isfinite(startHeadingDeg)) return std::string();
    if (lapArcLengthM <= 0.0) return std::string();
    long lengthBucket = static_cast<long>(std::lround(lapArcLengthM / 10.0));
    // Wrap into [0,360) before bucketing so 359 deg and 1 deg are adjacent.
    double heading = std::fmod(startHeadingDeg, 360.0);
    if (heading < 0.0) heading += 360.0;
    long headingBucket = static_cast<long>(std::lround(heading / 15.0)) % 24;
    return "L" + std::to_string(lengthBucket) + "H" + std::to_string(headingBucket);
}

// ============================================================================
// CornerKey - stable enough that "T7" in next week's file is the same T7.
// ============================================================================
struct CornerKey {
    std::string trackId;
    std::string layoutId;
    int sequenceIndex = -1;             // 1-based T1..Tn; -1 for CharacterBucket
    CornerClass cls = CornerClass::Unknown;
    int apexX = 0, apexZ = 0;           // rounded metres; 0 for Tier 2/3
    CornerTier tier = CornerTier::EventSequence;

    bool sameIdentityAs(const CornerKey& o) const {
        return trackId == o.trackId && layoutId == o.layoutId &&
               sequenceIndex == o.sequenceIndex && cls == o.cls &&
               apexX == o.apexX && apexZ == o.apexZ && tier == o.tier;
    }
    bool operator==(const CornerKey& o) const { return sameIdentityAs(o); }
    bool operator!=(const CornerKey& o) const { return !sameIdentityAs(o); }

    // Strict weak ordering for std::map pooling.
    bool operator<(const CornerKey& o) const {
        if (trackId        != o.trackId)        return trackId < o.trackId;
        if (layoutId       != o.layoutId)       return layoutId < o.layoutId;
        if (sequenceIndex  != o.sequenceIndex)  return sequenceIndex < o.sequenceIndex;
        if (cls            != o.cls)            return cls < o.cls;
        if (apexX          != o.apexX)          return apexX < o.apexX;
        if (apexZ          != o.apexZ)          return apexZ < o.apexZ;
        return tier < o.tier;
    }
};
