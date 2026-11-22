//---------------------------------------------------------------------------
// CornerAnalysis.h - Stage 2a: track-corner data model.
//
// Spec: docs/Motec_data_analyser_reflexion/
//         Motec_data_analyser_Stage2_Corner_Behaviour_Lap_Tendency.md, section 5.
//
// IMPORTANT INCLUDE ORDER: this header needs StatSummary, PhaseAccumulator,
// DamperWheelStats and kDrivingPhaseCount from MotecSetupAnalyzer.h, and
// MotecSetupAnalyzer.h's LapStats holds std::vector<CornerStats>. It is
// therefore included BY MotecSetupAnalyzer.h immediately before LapStats and
// must not be included directly from a .cpp.
//
// Naming: "corner" here always means a TRACK CORNER. The wheel-station sense
// (LF/RF/LR/RR) was renamed to DamperWheelStats etc. so the two never collide.
//---------------------------------------------------------------------------

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <vector>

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

// ============================================================================
// LapGeometry - what a lap accumulates from the position channels.
//
// Deliberately keeps only running totals: Stage 2 does not retain raw samples
// (spec 5.4 item 4). Feeds the layout fingerprint (spec 5.3.1 item 2) and the
// Tier 1 corner ordering.
//
// Axis assumption: arc length is the full 3D distance (so elevation counts,
// which also helps separate layouts), and the start/finish heading is measured
// in the X/Z plane. If a profile ever turns out not to use X/Z as the ground
// plane, the heading bucket changes but stays *consistent* for that profile -
// and the fingerprint is only ever compared against itself across sessions of
// the same simulator, so a stable-but-arbitrary axis choice is harmless.
// ============================================================================
struct LapGeometry {
    bool hasXyz = false;              // at least one finite XYZ triple was seen
    bool hasGps = false;              // at least one finite lat/lon pair was seen
    double arcLengthM = 0.0;          // sum of sample-to-sample 3D distance
    double startHeadingDeg = std::numeric_limits<double>::quiet_NaN();
    std::size_t xyzSampleCount = 0;
    std::size_t gpsSampleCount = 0;

    // Pass the position in metres; any component that is absent must be NaN.
    void addXyz(double x, double y, double z) {
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
        hasXyz = true;
        ++xyzSampleCount;
        if (!prevHas_) {
            prevX_ = x; prevY_ = y; prevZ_ = z;
            prevHas_ = true;
            return;
        }
        const double dx = x - prevX_, dy = y - prevY_, dz = z - prevZ_;
        arcLengthM += std::sqrt(dx * dx + dy * dy + dz * dz);
        // Heading comes from the first segment with real movement in the X/Z
        // plane; a stationary car at the start would give a meaningless angle.
        if (!std::isfinite(startHeadingDeg) && (dx * dx + dz * dz) > 1e-6)
            startHeadingDeg = std::atan2(dz, dx) * 57.29577951308232;
        prevX_ = x; prevY_ = y; prevZ_ = z;
    }

    // GPS is recorded for coverage only. Arc length and heading come from XYZ:
    // every profile that exposes GPS in a file also exposes Position X/Y/Z, so
    // a second lat/lon integration path would never run and could not be
    // tested against real data.
    void addGps(double latDeg, double lonDeg) {
        if (!std::isfinite(latDeg) || !std::isfinite(lonDeg)) return;
        hasGps = true;
        ++gpsSampleCount;
    }

    // True when there is enough geometry to derive a layoutId.
    bool layoutFingerprintUsable() const {
        return hasXyz && xyzSampleCount >= 2 && arcLengthM > 0.0 &&
               std::isfinite(startHeadingDeg);
    }

private:
    double prevX_ = 0.0, prevY_ = 0.0, prevZ_ = 0.0;
    bool prevHas_ = false;
};

// ============================================================================
// StatSummary pooling.
// StatSummary is sum/min/max/count only (no stddev), so min/max must be guarded
// on the source being non-empty or an empty source would poison the extremes.
// Mirrors PhaseAccumulator::merge() exactly.
// ============================================================================
inline void mergeStatSummary(StatSummary& dst, const StatSummary& src) {
    if (src.count == 0) return;
    if (dst.count == 0) { dst = src; return; }
    dst.sum += src.sum;
    if (src.min < dst.min) dst.min = src.min;
    if (src.max > dst.max) dst.max = src.max;
    dst.count += src.count;
}

// ============================================================================
// CornerStats - one track corner, one lap.
// Accumulators are corner-scoped copies of the lap-scoped ones in LapStats:
// same types, same merge() semantics (spec 5.1).
// ============================================================================
struct CornerStats {
    CornerKey key;

    // Per-lap wall position. NOT pooled (spec 5.3.2) - averaging wall times
    // across laps is meaningless; the representative lap keeps its values.
    double startTimeSec = 0.0;
    double endTimeSec   = 0.0;

    double durationSec = 0.0;           // time-in-corner: the aggregation weight
    double arcLengthM  = std::numeric_limits<double>::quiet_NaN();
    double minSpeedKmh = std::numeric_limits<double>::quiet_NaN();

    // Pooled across laps as distributions, not scalars: the lap-to-lap spread
    // is what the confidence score needs (spec 6).
    StatSummary exitSpeed;              // km/h at corner exit
    StatSummary apexLatG;               // signed; |mean| is the class input, sign is direction

    // Left/right comes from the SIGN of steerAngle, matching PhaseAccumulator::add()
    // (steer > 0 = left). Do NOT introduce a second convention here.
    bool isLeftHander = true;
    // Set when merged corners disagreed on direction: keys matched but the
    // corners differ. Pooling turns this into a caveat + confidence cap.
    bool directionConflict = false;

    // Phase-scoped evidence, same phases as LapStats::phases[].
    PhaseAccumulator phases[kDrivingPhaseCount];

    // Per-wheel evidence inside this corner only.
    DamperWheelStats damperLF, damperRF, damperLR, damperRR;
    StatSummary wheelSlipLF,  wheelSlipRF,  wheelSlipLR,  wheelSlipRR;
    StatSummary brakeTorqueLF, brakeTorqueRF, brakeTorqueLR, brakeTorqueRR;
    StatSummary susTravelLF,  susTravelRF,  susTravelLR,  susTravelRR;
    StatSummary bumpStopLF,   bumpStopRF,   bumpStopLR,   bumpStopRR;

    std::size_t sampleCount = 0;

    // Pools the same corner across laps. No-op when the keys differ (spec 5.3.2)
    // - a mismatch here is a bug in the caller's grouping, never something to
    // average away.
    void merge(const CornerStats& other) {
        if (!(key.sameIdentityAs(other.key))) return;

        // startTimeSec / endTimeSec deliberately untouched.
        durationSec += other.durationSec;
        if (std::isfinite(other.arcLengthM))
            arcLengthM = std::isfinite(arcLengthM) ? arcLengthM + other.arcLengthM : other.arcLengthM;
        if (std::isfinite(other.minSpeedKmh))
            minSpeedKmh = std::isfinite(minSpeedKmh) ? std::min(minSpeedKmh, other.minSpeedKmh)
                                                     : other.minSpeedKmh;

        mergeStatSummary(exitSpeed, other.exitSpeed);
        mergeStatSummary(apexLatG,  other.apexLatG);

        if (sampleCount > 0 && other.sampleCount > 0 && isLeftHander != other.isLeftHander)
            directionConflict = true;
        else if (sampleCount == 0)
            isLeftHander = other.isLeftHander;

        for (int p = 0; p < kDrivingPhaseCount; ++p)
            phases[p].merge(other.phases[p]);

        damperLF.merge(other.damperLF);
        damperRF.merge(other.damperRF);
        damperLR.merge(other.damperLR);
        damperRR.merge(other.damperRR);

        mergeStatSummary(wheelSlipLF,   other.wheelSlipLF);
        mergeStatSummary(wheelSlipRF,   other.wheelSlipRF);
        mergeStatSummary(wheelSlipLR,   other.wheelSlipLR);
        mergeStatSummary(wheelSlipRR,   other.wheelSlipRR);

        mergeStatSummary(brakeTorqueLF, other.brakeTorqueLF);
        mergeStatSummary(brakeTorqueRF, other.brakeTorqueRF);
        mergeStatSummary(brakeTorqueLR, other.brakeTorqueLR);
        mergeStatSummary(brakeTorqueRR, other.brakeTorqueRR);

        mergeStatSummary(susTravelLF,   other.susTravelLF);
        mergeStatSummary(susTravelRF,   other.susTravelRF);
        mergeStatSummary(susTravelLR,   other.susTravelLR);
        mergeStatSummary(susTravelRR,   other.susTravelRR);

        mergeStatSummary(bumpStopLF,    other.bumpStopLF);
        mergeStatSummary(bumpStopRF,    other.bumpStopRF);
        mergeStatSummary(bumpStopLR,    other.bumpStopLR);
        mergeStatSummary(bumpStopRR,    other.bumpStopRR);

        sampleCount += other.sampleCount;
    }

    // Mean |latG| over the corner; NaN when no lateral data was recorded.
    double meanAbsApexLatG() const {
        if (apexLatG.count == 0) return std::numeric_limits<double>::quiet_NaN();
        return std::abs(apexLatG.average());
    }
};

// ============================================================================
// CornerEvidence - one corner pooled across all valid laps, plus the trust
// metadata spec 6 requires. Every corner-level assertion carries its confidence.
// ============================================================================
struct CornerEvidence {
    CornerKey key;
    CornerStats pooled;
    int    lapsObserved = 0;        // valid laps that contained this corner
    int    totalValidLaps = 0;
    double confidence = 0.0;        // spec 6
    double timeShare  = 0.0;        // pooled.durationSec / sum of all corners' durationSec
    CornerClass cls = CornerClass::Unknown;
    std::vector<std::string> caveats;   // e.g. "identity inferred (Tier 2)"
};

// ============================================================================
// Tier 3 bucketing (spec 5.2). Explicit bounds so this is testable without
// g_thresholds; the caller passes the [CornerSegmentation] values.
// latGMediumMin / latGHighMin are mean |latG| boundaries in g. Duration is
// deliberately not an input: lateral load alone separates low / medium / high.
// ============================================================================
inline CornerClass classifyCornerClass(double meanAbsLatG,
                                       bool leftHander,
                                       double latGMediumMin,
                                       double latGHighMin) {
    if (!std::isfinite(meanAbsLatG)) return CornerClass::Unknown;
    if (meanAbsLatG >= latGHighMin)
        return leftHander ? CornerClass::HighLeft   : CornerClass::HighRight;
    if (meanAbsLatG >= latGMediumMin)
        return leftHander ? CornerClass::MediumLeft : CornerClass::MediumRight;
    return leftHander ? CornerClass::LowLeft : CornerClass::LowRight;
}
