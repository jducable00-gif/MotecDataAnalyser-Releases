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
#include <sstream>
#include <string>
#include <vector>

#include "CornerIdentity.h"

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

    // Where the apex sits along the lap, in metres from the start/finish line.
    // This is the Tier 1 identity coordinate: unlike the apex's X/Z position it
    // is monotonic along the lap, so the same corner lands within tens of
    // metres lap to lap and can be matched by proximity (see poolCorners).
    // Set once by the segmenter and then left alone by merge() - the first lap
    // to create the entry supplies the representative position.
    double apexArcM = std::numeric_limits<double>::quiet_NaN();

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

// ============================================================================
// poolCorners - merge one lap's corner list into a per-corner accumulation
// across laps (spec 5.3.2).
//
// Tier 1 matching is by PROXIMITY, not key equality: the same physical corner
// lands tens of metres apart lap to lap (measured 0..30 m typical, 68 m worst
// on a real AMS2 file), so exact coordinates never repeat. A lap corner joins
// the nearest pooled entry whose apex is within matchToleranceM along the lap;
// otherwise it starts a new entry. Tolerance is a parameter rather than read
// from g_thresholds so the function stays testable without global state.
//
// A corner that only appears in some laps therefore never drags the others
// down, and a lap that missed a corner simply contributes nothing.
//
// `out` must be empty on the first call for a report; it is then reused as the
// accumulator. Returns false (and leaves `out` untouched) when a lap's corners
// use a different identity tier than the first lap - pooling Tier 1 and Tier 3
// keys would silently produce two entries per corner.
// ============================================================================
inline bool poolCorners(std::vector<CornerStats>& out,
                        const std::vector<CornerStats>& lapCorners,
                        CornerTier& tierInOut,
                        double matchToleranceM = 50.0) {
    if (lapCorners.empty())
        return true;
    if (!out.empty() && out.front().key.tier != lapCorners.front().key.tier)
        return false;
    tierInOut = lapCorners.front().key.tier;

    for (std::size_t i = 0; i < lapCorners.size(); ++i) {
        const CornerStats& src = lapCorners[i];
        std::size_t best = out.size();
        double bestDist = 0.0;
        for (std::size_t j = 0; j < out.size(); ++j) {
            if (!(out[j].key.sameIdentityAs(src.key)))
                continue;
            // Tier 3 keys are already the identity (exact bucket equality), so
            // the first match wins. Tier 1 keys are only coarse-identical, so
            // pick the nearest apex along the lap.
            if (src.key.tier == CornerTier::CharacterBucket) {
                best = j;
                bestDist = 0.0;
                break;
            }
            const double a = out[j].apexArcM;
            const double b = src.apexArcM;
            if (!std::isfinite(a) || !std::isfinite(b))
                continue;   // no position to match on: never merge blind
            const double dist = std::fabs(a - b);
            if (dist > matchToleranceM)
                continue;
            if (best == out.size() || dist < bestDist) {
                best = j;
                bestDist = dist;
            }
        }
        if (best != out.size())
            out[best].merge(src);
        else
            out.push_back(src);
    }
    return true;
}

// Tunables for buildCornerEvidence, mirroring the [CornerSegmentation] keys.
// Passed in rather than read from g_thresholds so this stays testable without
// global state (the corner harness owns its own Thresholds instance).
struct CornerEvidenceOptions {
    double tier2ConfidenceCap   = 0.65;
    int    minLapsReproduced    = 3;
    double latGMediumClassMin   = 0.50;   // cornerLowLatGClassMax
    double latGHighClassMin     = 0.90;   // cornerHighLatGClassMin
    // Drop corners seen in fewer laps than this before anything is computed, so
    // they cannot dilute the time shares of the corners that do reproduce.
    // Spec 6: a corner that does not reproduce is not a tendency. 0 disables the
    // filter. Segmentation leaves a handful of one-lap detections per session
    // (a corner split by a kerb strike, a merge that happened on one lap only);
    // they are real detections but they are not corners of the track.
    int    minLapsForTable      = 0;
};

// Turns pooled CornerStats into the reportable CornerEvidence set: time shares,
// class, confidence and the caveats spec 6 requires. Pure function of its
// inputs - no thresholds, no I/O.
//
// lapsObserved comes from apexLatG.count: buildDraft() adds exactly one apex
// sample per corner per lap, so that count IS the number of laps the corner
// was seen in.
inline std::vector<CornerEvidence> buildCornerEvidence(
        const std::vector<CornerStats>& pooled,
        int totalValidLaps,
        const CornerEvidenceOptions& opts = CornerEvidenceOptions()) {
    std::vector<CornerEvidence> out;
    if (pooled.empty())
        return out;

    // Filter before the time share is computed, so a corner that only appeared
    // on one lap cannot take a slice of the lap away from the corners that
    // reproduce.
    std::vector<const CornerStats*> kept;
    kept.reserve(pooled.size());
    for (std::size_t i = 0; i < pooled.size(); ++i) {
        if (opts.minLapsForTable > 0 &&
            static_cast<int>(pooled[i].apexLatG.count) < opts.minLapsForTable)
            continue;
        kept.push_back(&pooled[i]);
    }
    if (kept.empty())
        return out;

    double totalDurationSec = 0.0;
    for (std::size_t i = 0; i < kept.size(); ++i)
        if (std::isfinite(kept[i]->durationSec) && kept[i]->durationSec > 0.0)
            totalDurationSec += kept[i]->durationSec;

    out.reserve(kept.size());
    for (std::size_t i = 0; i < kept.size(); ++i) {
        const CornerStats& c = *kept[i];
        CornerEvidence e;
        e.key            = c.key;
        e.pooled         = c;
        e.cls            = c.key.cls;
        e.totalValidLaps = totalValidLaps;
        e.lapsObserved   = static_cast<int>(c.apexLatG.count);

        if (e.cls == CornerClass::Unknown)
            e.cls = classifyCornerClass(c.meanAbsApexLatG(), c.isLeftHander,
                                        opts.latGMediumClassMin, opts.latGHighClassMin);

        e.timeShare = (totalDurationSec > 0.0 && std::isfinite(c.durationSec))
            ? c.durationSec / totalDurationSec : 0.0;

        // Spec 6: reproduce across laps or it is not a tendency. Two factors,
        // both saturating at 1, so a corner seen in 2 of 8 laps scores low on
        // reproduction and one seen in 8 of 8 scores full.
        double conf = 1.0;
        if (totalValidLaps > 0)
            conf *= std::min(1.0, static_cast<double>(e.lapsObserved) / totalValidLaps);
        if (opts.minLapsReproduced > 0)
            conf *= std::min(1.0, static_cast<double>(e.lapsObserved) / opts.minLapsReproduced);

        // A non-geometric identity is inferred, so the corner's name may not
        // survive a different layout or simulator. Spec 6 caps Tier 2
        // explicitly; Tier 3 is strictly weaker, so it gets the same cap.
        if (c.key.tier != CornerTier::Geometric) {
            conf = std::min(conf, opts.tier2ConfidenceCap);
            std::ostringstream oss;
            oss << "corner identity inferred (Tier "
                << (c.key.tier == CornerTier::EventSequence ? 2 : 3)
                << ") - corner names may not match another session";
            e.caveats.push_back(oss.str());
        }

        if (c.directionConflict) {
            conf = std::min(conf, opts.tier2ConfidenceCap);
            e.caveats.push_back("merged corners disagree on left/right");
        }

        if (opts.minLapsReproduced > 0 && e.lapsObserved < opts.minLapsReproduced) {
            std::ostringstream oss;
            oss << "observed in " << e.lapsObserved << " of " << totalValidLaps
                << " valid laps - reported as observed, not as a tendency";
            e.caveats.push_back(oss.str());
        }

        e.confidence = std::max(0.0, std::min(1.0, conf));
        out.push_back(std::move(e));
    }

    // Deterministic report order. Tier 1 keys are only coarse-identical (see
    // CornerKey), so the key alone cannot order corners of one layout - sort by
    // apex position along the lap, falling back to the key for Tier 3.
    std::sort(out.begin(), out.end(),
              [](const CornerEvidence& a, const CornerEvidence& b) {
                  if (a.key.tier == CornerTier::Geometric &&
                      b.key.tier == CornerTier::Geometric) {
                      const double pa = a.pooled.apexArcM;
                      const double pb = b.pooled.apexArcM;
                      if (std::isfinite(pa) && std::isfinite(pb) && pa != pb)
                          return pa < pb;
                  }
                  if (!(a.key == b.key)) return a.key < b.key;
                  return a.key.sequenceIndex < b.key.sequenceIndex;
              });
    return out;
}
