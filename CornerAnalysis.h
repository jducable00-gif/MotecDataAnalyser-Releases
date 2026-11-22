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

// True when the track identity is unusable as a pooling key (spec 5.3.1 item 3).
// A key built from a placeholder silently pools unrelated sessions together.
inline bool isUnusableTrackId(const std::string& trackId) {
    return trackId.empty();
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
