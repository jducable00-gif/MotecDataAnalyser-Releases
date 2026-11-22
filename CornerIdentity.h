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
// database.
//
// IMPORTANT: this must be called ONCE per session and the result reused for
// every lap (see the latch in parseMotecLd). Measured on a real 22-lap AMS2
// Road America file, the per-lap XYZ-integrated arc length spans 6445..6481 m
// and the per-lap start/finish heading spans 28 deg, because both are derived
// from wherever the first "moving" sample of that lap happens to land. No
// bucket coarse enough to keep those in one bin would still discriminate two
// layouts of the same circuit. Latching one fingerprint per session makes the
// intra-session spread irrelevant; the buckets below only have to absorb
// session-to-session variation.
//
// Buckets are coarse (250 m, 45 deg) on that basis. Layouts of one circuit
// differ by hundreds of metres, so 250 m still discriminates. A session whose
// arc length happens to straddle a bucket boundary gets a different layoutId
// and therefore does not pool with the previous session - a safe failure,
// since pooling the wrong corners would be worse.
// Returns "" when either input is not finite - the caller must then degrade
// to a lower tier instead of keying on a meaningless fingerprint.
inline std::string deriveLayoutId(double lapArcLengthM, double startHeadingDeg) {
    if (!std::isfinite(lapArcLengthM) || !std::isfinite(startHeadingDeg)) return std::string();
    if (lapArcLengthM <= 0.0) return std::string();
    long lengthBucket = static_cast<long>(std::lround(lapArcLengthM / 250.0));
    // Wrap into [0,360) before bucketing so 359 deg and 1 deg are adjacent.
    double heading = std::fmod(startHeadingDeg, 360.0);
    if (heading < 0.0) heading += 360.0;
    long headingBucket = static_cast<long>(std::lround(heading / 45.0)) % 8;
    return "L" + std::to_string(lengthBucket) + "H" + std::to_string(headingBucket);
}

// A lap must be at least this long before its geometry is trusted to define
// the session's layout fingerprint. Out-laps and pit laps are tens of metres
// and would otherwise stamp the whole session with meaningless geometry.
inline bool isLayoutLengthPlausible(double lapArcLengthM) {
    return std::isfinite(lapArcLengthM) && lapArcLengthM >= 500.0;
}

// ============================================================================
// CornerKey - stable enough that "T7" in next week's file is the same T7.
// ============================================================================
// What the key carries is only the COARSE part of Tier 1 identity: which
// circuit, which layout, which tier. Two corners of the same layout therefore
// compare equal here, and deciding whether they are the same *physical*
// corner is done by poolCorners(), which adds a proximity test on
// CornerStats::apexArcM. That split is deliberate - see the three measured
// failures below, each of which made exact key equality useless on a real
// 22-lap AMS2 Road America file (221 pooled entries instead of ~14):
//
//   * rounded whole-metre apex coordinates never repeat across laps (the same
//     corner drifts 0..30 m, worst case 68 m), so equality never fired;
//   * sequenceIndex shifts when one lap detects a corner another lap missed
//     (10..14 corners per lap in that file);
//   * the character bucket flips when one lap's apex load straddles a class
//     boundary, splitting one corner into two.
//
// For Tier 3 (CharacterBucket) the bucket IS the identity, so cls stays in
// play there and equality is exact.
struct CornerKey {
    std::string trackId;
    std::string layoutId;
    // Display rank only (T1..Tn along the lap); never part of identity. -1 for
    // Tier 3, which has no along-lap ordering.
    int sequenceIndex = -1;
    // Tier 3 identity. For Tier 1 this is left Unknown and the class is
    // re-derived from the pooled data in buildCornerEvidence().
    CornerClass cls = CornerClass::Unknown;
    CornerTier tier = CornerTier::EventSequence;

    bool isValid() const {
        if (isUnusableTrackId(trackId))
            return false;
        if (tier == CornerTier::CharacterBucket)
            return cls != CornerClass::Unknown;
        return true;
    }

    bool sameIdentityAs(const CornerKey& o) const {
        if (trackId != o.trackId || layoutId != o.layoutId || tier != o.tier)
            return false;
        if (tier == CornerTier::CharacterBucket)
            return cls == o.cls;
        return true;
    }
    bool operator==(const CornerKey& o) const { return sameIdentityAs(o); }
    bool operator!=(const CornerKey& o) const { return !sameIdentityAs(o); }

    // Strict weak ordering over exactly the fields equality uses, so std::sort
    // and equality agree. Consequence: all Tier 1 keys of one layout compare
    // equivalent, so anything that sorts corners must break the tie itself
    // (buildCornerEvidence sorts by apexArcM).
    bool operator<(const CornerKey& o) const {
        if (trackId  != o.trackId)  return trackId < o.trackId;
        if (layoutId != o.layoutId) return layoutId < o.layoutId;
        if (tier     != o.tier)     return tier < o.tier;
        if (tier == CornerTier::CharacterBucket) return cls < o.cls;
        return false;
    }
};
