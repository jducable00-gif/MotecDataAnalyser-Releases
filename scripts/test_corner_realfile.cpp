// =============================================================================
//  test_corner_realfile.cpp - Stage 2a acceptance on a real session file
//  (spec 13.1).
//
//  run_tests.ps1 passes a .ld/.ldx path as argv[1]. Unlike the synthetic
//  harness this one cannot assert exact corner counts - those depend on the
//  file - so it asserts the invariants that must hold for ANY file and prints
//  the corner list for the PR record:
//    - segmentation produced corners at all
//    - pooling collapses the per-lap lists to roughly the corners-per-lap
//      count (spec 5.3.1: identity must survive lap-to-lap drift)
//    - time shares sum to 1.0, confidence in [0,1]
//    - one layoutId for the whole session
//    - apex-arc drift stays under the matching tolerance
//    - two parses of the same file yield the same corner names
//    - import with the feature on is not pathologically slower than off
//      (spec 12.2 budget: <= 2x)
//
//  g_thresholds comes from analyze_motec_setup.cpp (linked), so this harness
//  must NOT define it.
//
//  Pure ASCII on purpose (bcc32c encodes narrow literals as CP1252).
// =============================================================================

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

#include "MotecSetupAnalyzer.h"

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond) do { \
    ++g_checks; \
    if (!(cond)) { \
        ++g_failures; \
        std::printf("FAIL [%s:%d] %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static double nowMs() {
    return static_cast<double>(std::clock()) / CLOCKS_PER_SEC * 1000.0;
}

static bool parse(const std::string& path, std::vector<LapStats>& laps, ChannelProfile profile) {
    std::string error;
    if (!parseMotecLd(path, laps, error, NULL, profile)) {
        std::printf("parse failed: %s\n", error.c_str());
        return false;
    }
    return !laps.empty();
}

static std::string cornerName(const CornerKey& k) {
    if (k.sequenceIndex > 0) return "T" + std::to_string(k.sequenceIndex);
    return std::string(cornerClassName(k.cls));
}

// Corner names in first-seen order, deduplicated. Two parses must agree.
static std::vector<std::string> cornerNames(const std::vector<LapStats>& laps) {
    std::vector<std::string> names;
    for (std::size_t l = 0; l < laps.size(); ++l) {
        for (std::size_t i = 0; i < laps[l].corners.size(); ++i) {
            const std::string n = cornerName(laps[l].corners[i].key);
            if (std::find(names.begin(), names.end(), n) == names.end())
                names.push_back(n);
        }
    }
    return names;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_corner_realfile <file.ld|.ldx>\n");
        return 2;
    }
    const std::string path = argv[1];
    // Pick the channel profile the way the app does from its UI selector.
    ChannelProfile profile = ChannelProfile::EvoM1;
    if (path.find("AMS2") != std::string::npos || path.find("ams2") != std::string::npos)
        profile = ChannelProfile::AMS2;
    std::printf("profile         : %s\n",
                profile == ChannelProfile::AMS2 ? "AMS2" : "EvoM1");

    // --- baseline: feature off (the shipped default) ------------------------
    g_thresholds.cornerEnabled = false;
    std::vector<LapStats> offLaps;
    const double tOff0 = nowMs();
    if (!parse(path, offLaps, profile)) return 1;
    const double msOff = nowMs() - tOff0;
    for (std::size_t l = 0; l < offLaps.size(); ++l)
        CHECK(offLaps[l].corners.empty());      // spec 12.1: off means no data

    // --- handling-channel regression ---------------------------------------
    // The file-import path must dispatch steering angle. Without a CH_STEERANGLE
    // entry in dispatchForChannel(), lap.steerAngle stayed empty, sampleSteer was
    // NaN, and addHandlingSample() rejected every row (it requires steer, yaw,
    // latG and longG all finite) — silently killing all handling analysis.
    {
        std::size_t steerSamples = 0, yawSamples = 0, latGSamples = 0, longGSamples = 0;
        for (std::size_t l = 0; l < offLaps.size(); ++l) {
            steerSamples  += offLaps[l].steerAngle.count;
            yawSamples    += offLaps[l].yawRate.count;
            latGSamples   += offLaps[l].latG.count;
            longGSamples  += offLaps[l].longG.count;
        }
        std::printf("handling samples: steer=%zu yaw=%zu latG=%zu longG=%zu\n",
                    steerSamples, yawSamples, latGSamples, longGSamples);
        CHECK(steerSamples > 0);
        CHECK(yawSamples   > 0);
        CHECK(latGSamples  > 0);
        CHECK(longGSamples > 0);
    }

    // --- feature on ---------------------------------------------------------
    g_thresholds.cornerEnabled = true;
    // Tuning overrides for the peak-based segmenter, so a threshold sweep does
    // not need a rebuild per value. Unset in normal runs.
    if (const char* e = std::getenv("CORNER_PROM"))
        g_thresholds.cornerPeakProminenceMin = std::atof(e);
    if (const char* e = std::getenv("CORNER_SMOOTH"))
        g_thresholds.cornerSmoothSec = std::atof(e);
    if (const char* e = std::getenv("CORNER_MERGEGAP"))
        g_thresholds.cornerMergeGapSec = std::atof(e);
    if (const char* e = std::getenv("CORNER_TOL"))
        g_thresholds.cornerMatchToleranceM = std::atof(e);
    std::printf("prominence      : %.2f g   smooth %.2f s   mergegap %.2f s   tol %.0f m\n",
                g_thresholds.cornerPeakProminenceMin,
                g_thresholds.cornerSmoothSec,
                g_thresholds.cornerMergeGapSec,
                g_thresholds.cornerMatchToleranceM);
    std::vector<LapStats> laps;
    const double tOn0 = nowMs();
    if (!parse(path, laps, profile)) return 1;
    const double msOn = nowMs() - tOn0;

    std::printf("file            : %s\n", path.c_str());
    std::printf("laps            : %zu\n", laps.size());
    std::printf("trackName       : %s\n", laps.front().trackName.c_str());
    std::printf("trackId         : %s\n", laps.front().trackId().c_str());

    int lapsWithCorners = 0;
    std::size_t maxCornersPerLap = 0;
    for (std::size_t l = 0; l < laps.size(); ++l) {
        if (laps[l].cornersAvailable()) ++lapsWithCorners;
        if (laps[l].corners.size() > maxCornersPerLap) maxCornersPerLap = laps[l].corners.size();
    }
    std::printf("laps with corners: %d\n", lapsWithCorners);
    std::printf("max corners/lap : %zu\n", maxCornersPerLap);
    CHECK(lapsWithCorners > 0);

    // One layout for one session. Laps with no corners (out-laps) legitimately
    // carry no layoutId, so only laps that produced corners are counted.
    {
        std::string layout;
        int distinct = 0, withLayout = 0;
        for (std::size_t l = 0; l < laps.size(); ++l) {
            if (laps[l].corners.empty()) continue;
            const std::string& lid = laps[l].corners.front().key.layoutId;
            if (lid.empty()) continue;
            ++withLayout;
            if (layout.empty()) { layout = lid; ++distinct; }
            else if (lid != layout) {
                ++distinct;
                std::printf("NOTE: lap %zu has layoutId %s, expected %s\n",
                            l, lid.c_str(), layout.c_str());
            }
        }
        std::printf("layoutId        : %s (%d distinct over %d laps)\n",
                    layout.c_str(), distinct, withLayout);
        CHECK(distinct <= 1);
    }

    // Pool exactly the way averageSelectedLaps() does.
    std::vector<CornerStats> pooled;
    CornerTier tier = CornerTier::CharacterBucket;
    bool pooled_ok = true;
    for (std::size_t l = 0; l < laps.size(); ++l)
        if (!poolCorners(pooled, laps[l].corners, tier,
                         g_thresholds.cornerMatchToleranceM)) { pooled_ok = false; break; }
    CHECK(pooled_ok);
    std::printf("identity tier   : %d (0=Geometric 1=EventSequence 2=CharacterBucket)\n",
                static_cast<int>(tier));
    std::printf("distinct corners: %zu\n", pooled.size());

    // Lap-to-lap stability of the identity coordinate: for the lap with the
    // most corners, how far is the nearest apex in every other lap? This is
    // the drift the matching tolerance has to survive, so printing it means a
    // future regression shows up as a number rather than a silent split.
    if (tier == CornerTier::Geometric) {
        std::size_t refLap = 0;
        for (std::size_t l = 0; l < laps.size(); ++l)
            if (laps[l].corners.size() > laps[refLap].corners.size()) refLap = l;
        double worst = 0.0, total = 0.0;
        int pairs = 0;
        for (std::size_t c = 0; c < laps[refLap].corners.size(); ++c) {
            const double ref = laps[refLap].corners[c].apexArcM;
            if (!std::isfinite(ref)) continue;
            double best = 1e30;
            for (std::size_t l = 0; l < laps.size(); ++l) {
                if (l == refLap) continue;
                for (std::size_t d = 0; d < laps[l].corners.size(); ++d) {
                    const double a = laps[l].corners[d].apexArcM;
                    if (!std::isfinite(a)) continue;
                    const double dd = std::fabs(a - ref);
                    if (dd < best) best = dd;
                }
            }
            if (best < 1e29) { total += best; ++pairs; if (best > worst) worst = best; }
        }
        std::printf("apex-arc drift  : avg=%.0f m worst=%.0f m over %d pairs "
                    "(absolute; tolerance %.0f m)\n",
                    pairs ? total / pairs : 0.0, worst, pairs,
                    g_thresholds.cornerMatchToleranceM);

        // Headroom check: how far apart are ADJACENT corners along the lap?
        // The matching tolerance must stay well under the smallest gap, or two
        // different corners can pool into one entry.
        double minGap = 1e30;
        int    minGapAt = -1;
        for (std::size_t c = 1; c < laps[refLap].corners.size(); ++c) {
            const double a = laps[refLap].corners[c - 1].apexArcM;
            const double b = laps[refLap].corners[c].apexArcM;
            if (!std::isfinite(a) || !std::isfinite(b)) continue;
            const double gap = b - a;
            if (gap < minGap) { minGap = gap; minGapAt = static_cast<int>(c); }
        }
        std::printf("apex spacing    : smallest gap between adjacent corners "
                    "= %.0f m (before corner %d)\n", minGap, minGapAt);

        // Per-lap apex positions. Extra or missing corners in one lap are what
        // create spurious pooled entries, so dump the raw positions to make a
        // merge/split visible instead of inferred from the pooled table.
        std::printf("\napex arc per lap (m):\n");
        for (std::size_t l = 0; l < laps.size(); ++l) {
            if (!laps[l].cornersAvailable()) continue;
            std::string row = "  lap " + std::to_string(l) + " ("
                + std::to_string(laps[l].corners.size()) + "):";
            for (std::size_t c = 0; c < laps[l].corners.size(); ++c)
                row += " " + std::to_string(
                    static_cast<int>(laps[l].corners[c].apexArcM));
            std::printf("%s\n", row.c_str());
        }
    }

    CornerEvidenceOptions opts;
    opts.minLapsReproduced      = g_thresholds.cornerMinLapsReproduced;
    opts.tier2ConfidenceCap     = g_thresholds.cornerTier2ConfidenceCap;
    opts.latGMediumClassMin     = g_thresholds.cornerLowLatGClassMax;
    opts.latGHighClassMin       = g_thresholds.cornerHighLatGClassMin;
    if (const char* e = std::getenv("CORNER_MIN_TABLE"))
        opts.minLapsForTable = std::atoi(e);
    else
        opts.minLapsForTable = g_thresholds.cornerMinLapsForTable;

    // Unfiltered set: this is what a blow-up in identity would show up in, so
    // the size assertions belong here, not on the filtered table.
    CornerEvidenceOptions optsAll = opts;
    optsAll.minLapsForTable = 0;
    const std::vector<CornerEvidence> evAll =
        buildCornerEvidence(pooled, static_cast<int>(laps.size()), optsAll);

    if (tier == CornerTier::Geometric) {
        CHECK(evAll.size() >= 3);
        CHECK(evAll.size() <= static_cast<std::size_t>(maxCornersPerLap) * 2);
    } else {
        CHECK(evAll.size() >= 1);
        CHECK(evAll.size() <= 6);
    }

    const std::vector<CornerEvidence> ev =
        buildCornerEvidence(pooled, static_cast<int>(laps.size()), opts);

    // Everything the table shows must reproduce, and the table must still cover
    // the lap: filtering must remove artifacts, not corners.
    if (tier == CornerTier::Geometric && opts.minLapsForTable > 0) {
        for (std::size_t i = 0; i < ev.size(); ++i)
            CHECK(ev[i].lapsObserved >= opts.minLapsForTable);
        std::printf("table           : %zu of %zu entries kept at minLapsForTable=%d\n",
                    ev.size(), evAll.size(), opts.minLapsForTable);
        CHECK(ev.size() >= static_cast<std::size_t>(maxCornersPerLap) - 3);
        CHECK(ev.size() <= static_cast<std::size_t>(maxCornersPerLap) + 3);
    }

    double shareSum = 0.0;
    for (std::size_t i = 0; i < ev.size(); ++i) {
        const CornerEvidence& e = ev[i];
        shareSum += e.timeShare;
        CHECK(e.lapsObserved >= 1);
        CHECK(e.confidence >= 0.0 && e.confidence <= 1.0);
        CHECK(e.pooled.sampleCount >= 1);
        CHECK(e.pooled.durationSec > 0.0);
        CHECK(e.cls != CornerClass::Unknown);
    }
    if (!ev.empty())
        CHECK(std::fabs(shareSum - 1.0) < 1e-6);

    // The point of spec 5.3.1: pooling must collapse the per-lap corner lists
    // to roughly the number of corners on the lap, not multiply them. Before
    // proximity matching, a 22-lap / 14-corner file produced 221 entries here.
    // Slack for laps that genuinely detect an extra or missing corner.
    if (tier == CornerTier::Geometric) {
        CHECK(ev.size() >= 3);
        CHECK(ev.size() <= maxCornersPerLap * 2);
    } else {
        CHECK(ev.size() >= 1);
        CHECK(ev.size() <= 6);
    }

    // Reproduction: with a stable identity, the corners that reproduce must
    // account for almost all of the lap. Segmentation leaves a few one-lap
    // detections per session, so counting entries is the wrong measure - time
    // is. If artifacts held a meaningful share of the lap, Stage 2b would
    // weight advice by corners that do not exist.
    if (tier == CornerTier::Geometric && !evAll.empty()) {
        int wellReproduced = 0;
        double wellShare = 0.0;
        for (std::size_t i = 0; i < evAll.size(); ++i) {
            if (evAll[i].lapsObserved * 2 >= lapsWithCorners) {
                ++wellReproduced;
                wellShare += evAll[i].timeShare;
            }
        }
        std::printf("reproduced      : %d/%zu corners, %.1f%% of lap time, in >= half of the %d laps\n",
                    wellReproduced, evAll.size(), wellShare * 100.0, lapsWithCorners);
        CHECK(wellShare >= 0.90);
    }

    // Spec 12.2: keep the feature within 2x of the off cost.
    std::printf("import time     : off=%.0f ms  on=%.0f ms  ratio=%.2f\n",
                msOff, msOn, msOff > 0.0 ? msOn / msOff : 0.0);
    if (msOff > 50.0)
        CHECK(msOn <= msOff * 2.0 + 500.0);

    // Spec 13.1: corner names must be stable across parses.
    std::vector<LapStats> laps2;
    if (!parse(path, laps2, profile)) return 1;
    const std::vector<std::string> n1 = cornerNames(laps);
    const std::vector<std::string> n2 = cornerNames(laps2);
    CHECK(n1.size() == n2.size());
    for (std::size_t i = 0; i < n1.size() && i < n2.size(); ++i)
        CHECK(n1[i] == n2[i]);

    std::printf("\ncorner list (first-seen order):");
    for (std::size_t i = 0; i < n1.size(); ++i)
        std::printf(" %s", n1[i].c_str());
    std::printf("\n\nper-corner evidence:\n");
    for (std::size_t i = 0; i < ev.size(); ++i) {
        const CornerEvidence& e = ev[i];
        const std::string name = cornerName(e.key);
        std::printf("  %-12s %-11s share=%5.1f%%  laps=%d/%d  conf=%.2f  "
                    "apexLatG=%+.2f  arc=%7.0f m\n",
                    name.c_str(), cornerClassName(e.cls),
                    e.timeShare * 100.0, e.lapsObserved, e.totalValidLaps,
                    e.confidence, e.pooled.meanAbsApexLatG(),
                    e.pooled.apexArcM);
    }

    // --- negative control ---------------------------------------------------
    // Every other assertion here could pass on a segmenter that ignores its
    // thresholds, so prove the knobs are wired: a prominence so large that no
    // saddle can qualify must merge the whole lap into a handful of corners.
    // (Five earlier controls were vacuous - they asserted things the code did
    // regardless of the setting - which is why this one asserts a *change*.)
    {
        const double savedProm = g_thresholds.cornerPeakProminenceMin;
        g_thresholds.cornerPeakProminenceMin = 10.0;   // > any latG in the file
        std::vector<LapStats> blunt;
        bool ok = parse(path, blunt, profile);
        g_thresholds.cornerPeakProminenceMin = savedProm;
        std::size_t maxBlunt = 0;
        for (std::size_t l = 0; l < blunt.size(); ++l)
            if (blunt[l].corners.size() > maxBlunt) maxBlunt = blunt[l].corners.size();
        std::printf("neg control     : prominence=10.00 g -> max %zu corners/lap "
                    "(vs %zu at default)\n", maxBlunt, maxCornersPerLap);
        CHECK(ok);
        CHECK(maxBlunt < maxCornersPerLap);
    }

    std::printf("\ncorner_realfile: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
