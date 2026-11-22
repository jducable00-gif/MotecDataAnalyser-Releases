// =============================================================================
//  test_corner_analysis.cpp - Stage 2a corner segmentation / pooling suite.
//
//  Covers spec 13 items that are testable without real LD files:
//    A. Segmentation on synthetic latG square waves: corner count, boundaries,
//       sample counts, left/right from steer sign.
//    B. Merge-gap and minimum-duration/minimum-sample rejection.
//    C. Tier degradation: no position or no track id -> CharacterBucket + caveat.
//    D. Track identity normalisation and layoutId bucketing (spec 5.3.1).
//    E. Cross-lap pooling: lapsObserved, pooled duration/samples, merge() is a
//       no-op on a mismatched key, pooled histogram stddev survives merge.
//    F. Corner class boundaries (spec 5.2 Tier 3).
//    G. Absent channels stay empty rather than becoming zero.
//    H. Feature off by default (spec 12.1).
//    J. poolCorners() tier guard + buildCornerEvidence(): time shares, laps
//       observed, confidence factors, Tier 3 cap and caveats (spec 5.3.2 / 6).
//
//  Pure ASCII on purpose (bcc32c encodes narrow literals as CP1252).
//  This harness owns g_thresholds (analyze_motec_setup.cpp is not linked).
// =============================================================================

#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "MotecSetupAnalyzer.h"   // Thresholds, g_thresholds, StatSummary, LapStats
                                   // + CornerAnalysis.h / CornerSegmenter.h included by it

Thresholds g_thresholds = Thresholds();

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond) do { \
    ++g_checks; \
    if (!(cond)) { \
        ++g_failures; \
        std::printf("FAIL [%s:%d] %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static const double kDt = 0.1;

// ---------------------------------------------------------------------------
// Stream builder. A "corner" is `count` samples at a fixed latG/steer; straights
// are latG 0.05. Position advances along +x at 30 m/s unless disabled, so arc
// length grows monotonically with time (as in a real lap).
// ---------------------------------------------------------------------------
class StreamBuilder {
public:
    StreamBuilder() : t_(0.0), x_(0.0) {}

    void straight(int samples) {
        for (int i = 0; i < samples; ++i) push(0.05, 0.0, 200.0);
    }

    void corner(int samples, double latG, double steerDeg, double speedKmh) {
        for (int i = 0; i < samples; ++i) push(latG, steerDeg, speedKmh);
    }

    void setPosition(bool on) { position_ = on; }

    const std::vector<CornerSample>& samples() const { return buf_; }

private:
    void push(double latG, double steerDeg, double speedKmh) {
        CornerSample s;
        s.tSec     = t_;
        s.latG     = latG;
        s.steerDeg = steerDeg;
        s.yawDps   = latG * 50.0;
        s.speedKmh = speedKmh;
        if (position_) {
            s.x = x_;
            s.y = 0.0;
            s.z = 0.0;
            x_ += speedKmh / 3.6 * kDt;
        }
        t_ += kDt;
        buf_.push_back(s);
    }

    std::vector<CornerSample> buf_;
    double t_, x_;
    bool position_ = true;
};

static void feed(CornerSegmenter& seg, const std::vector<CornerSample>& v) {
    for (std::size_t i = 0; i < v.size(); ++i) seg.addSample(v[i]);
}

// Two clean corners: a left at 0.8 g and a right at 0.9 g, well separated.
static void buildTwoCorners(StreamBuilder& sb) {
    sb.straight(100);
    sb.corner(40,  0.80,  10.0, 90.0);
    sb.straight(100);
    sb.corner(40, -0.90, -12.0, 70.0);
    sb.straight(100);
}

// ===========================================================================
// A. Segmentation basics
// ===========================================================================
static void testSegmentationBasics() {
    StreamBuilder sb;
    buildTwoCorners(sb);

    CornerSegmenter seg;
    seg.setTrackIdentity("silverstone", "L500H0");
    feed(seg, sb.samples());
    const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);

    CHECK(r.corners.size() == 2);
    if (r.corners.size() != 2) return;

    CHECK(r.tier == CornerTier::Geometric);
    CHECK(r.noCornersDetected == false);
    CHECK(r.caveats.empty());

    const CornerStats& c0 = r.corners[0];
    const CornerStats& c1 = r.corners[1];

    // Boundaries are the first/last above-threshold sample, not the straights.
    CHECK(std::fabs(c0.startTimeSec - 10.0) < 1e-9);
    CHECK(std::fabs(c0.endTimeSec   - 13.9) < 1e-9);
    CHECK(c0.sampleCount == 40);
    CHECK(c1.sampleCount == 40);
    CHECK(std::fabs(c0.durationSec - 3.9) < 1e-9);

    // steer > 0 is left, matching PhaseAccumulator::add().
    CHECK(c0.isLeftHander == true);
    CHECK(c1.isLeftHander == false);
    CHECK(c0.directionConflict == false);

    // Apex is the peak |latG| sample; sign carries direction.
    CHECK(c0.apexLatG.count == 1);
    CHECK(std::fabs(c0.apexLatG.max - 0.80) < 1e-9);
    CHECK(std::fabs(c1.apexLatG.max - (-0.90)) < 1e-9);
    CHECK(std::fabs(c0.meanAbsApexLatG() - 0.80) < 1e-9);

    // Slowest sample inside the corner, not the lap minimum.
    CHECK(std::fabs(c0.minSpeedKmh - 90.0) < 1e-9);
    CHECK(std::fabs(c1.minSpeedKmh - 70.0) < 1e-9);

    // Identity: 1-based sequence, caller-supplied layout, non-zero apex.
    CHECK(c0.key.sequenceIndex == 1);
    CHECK(c1.key.sequenceIndex == 2);
    CHECK(c0.key.trackId == "silverstone");
    CHECK(c0.key.layoutId == "L500H0");
    CHECK(c0.key.tier == CornerTier::Geometric);
    CHECK(c0.key.apexX != 0);
    CHECK(c1.key.apexX > c0.key.apexX);   // ordered by distance from start/finish

    // Arc length within the corner: 40 samples at 90 km/h = 25 m/s * 3.9 s.
    CHECK(std::fabs(c0.arcLengthM - 97.5) < 1e-6);

    // Time shares (computed by the caller from durationSec) must sum to 1.
    const double total = c0.durationSec + c1.durationSec;
    const double s0 = c0.durationSec / total;
    const double s1 = c1.durationSec / total;
    CHECK(std::fabs(s0 + s1 - 1.0) < 1e-12);
    CHECK(s0 > 0.0 && s0 < 1.0);
}

// ===========================================================================
// B. Merge gap, minimum duration and minimum samples
// ===========================================================================
static void testRunAcceptance() {
    // Gap shorter than cornerMergeGapSec: one corner, not two.
    {
        StreamBuilder sb;
        sb.straight(50);
        sb.corner(40, 0.80, 10.0, 90.0);
        sb.straight(5);                       // 0.5 s < 0.8 s merge gap
        sb.corner(40, 0.80, 10.0, 90.0);
        sb.straight(50);
        CornerSegmenter seg;
        seg.setTrackIdentity("t", "L1H0");
        feed(seg, sb.samples());
        const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);
        CHECK(r.corners.size() == 1);
        // The brief dip is inside the run, so it is counted in the samples.
        if (!r.corners.empty()) CHECK(r.corners[0].sampleCount == 85);
    }

    // Gap longer than the merge gap: two corners.
    {
        StreamBuilder sb;
        sb.straight(50);
        sb.corner(40, 0.80, 10.0, 90.0);
        sb.straight(10);                      // 1.0 s > 0.8 s
        sb.corner(40, 0.80, 10.0, 90.0);
        sb.straight(50);
        CornerSegmenter seg;
        seg.setTrackIdentity("t", "L1H0");
        feed(seg, sb.samples());
        CHECK(seg.finalize(1000.0, 0.0).corners.size() == 2);
    }

    // Too short in time AND samples: noise, not a corner.
    {
        StreamBuilder sb;
        sb.straight(50);
        sb.corner(10, 0.80, 10.0, 90.0);      // 0.9 s, 10 samples
        sb.straight(50);
        CornerSegmenter seg;
        seg.setTrackIdentity("t", "L1H0");
        feed(seg, sb.samples());
        const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);
        CHECK(r.corners.empty());
        CHECK(r.noCornersDetected == true);
    }

    // Long enough in time but too few samples (low-rate feed): still rejected.
    {
        StreamBuilder sb;
        sb.straight(50);
        sb.corner(20, 0.80, 10.0, 90.0);      // 1.9 s but 20 < cornerMinSamples
        sb.straight(50);
        CornerSegmenter seg;
        seg.setTrackIdentity("t", "L1H0");
        feed(seg, sb.samples());
        CHECK(seg.finalize(1000.0, 0.0).corners.empty());
    }

    // No lateral data at all: no corners, and not reported as "no corners".
    {
        StreamBuilder sb;
        sb.straight(100);
        CornerSegmenter seg;
        seg.setTrackIdentity("t", "L1H0");
        feed(seg, sb.samples());
        const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);
        CHECK(r.corners.empty());
        CHECK(r.noCornersDetected == true);
    }
}

// ===========================================================================
// C. Tier degradation (spec 5.2)
// ===========================================================================
static void testTierDegradation() {
    StreamBuilder sb;
    buildTwoCorners(sb);

    // No position data -> Tier 3 with an explicit caveat.
    {
        StreamBuilder noPos;
        noPos.setPosition(false);
        buildTwoCorners(noPos);
        CornerSegmenter seg;
        seg.setTrackIdentity("silverstone", "L500H0");
        feed(seg, noPos.samples());
        const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);
        CHECK(r.tier == CornerTier::CharacterBucket);
        CHECK(r.caveats.size() == 1);
        CHECK(r.corners.size() == 2);
        if (r.corners.size() == 2) {
            CHECK(r.corners[0].key.tier == CornerTier::CharacterBucket);
            // Tier 3 keys on class only, which is what lets merge() pool them.
            CHECK(r.corners[0].key.sequenceIndex == -1);
            CHECK(r.corners[0].key.apexX == 0 && r.corners[0].key.apexZ == 0);
            CHECK(r.corners[0].key.cls == CornerClass::MediumLeft);
            CHECK(r.corners[1].key.cls == CornerClass::HighRight);
        }
    }

    // Position present but no usable track id -> Tier 3, different caveat.
    {
        CornerSegmenter seg;
        seg.setTrackIdentity("", "L500H0");
        feed(seg, sb.samples());
        const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);
        CHECK(r.tier == CornerTier::CharacterBucket);
        CHECK(r.caveats.size() == 1);
        if (!r.caveats.empty())
            CHECK(std::string(r.caveats[0]).find("track identity") != std::string::npos);
    }

    // Tier 3 buckets of the same class merge into one entry per class.
    {
        StreamBuilder same;
        same.setPosition(false);
        same.straight(50);
        same.corner(40,  0.80,  10.0, 90.0);
        same.straight(50);
        same.corner(40,  0.82,  11.0, 95.0);   // same class, same direction
        same.straight(50);
        CornerSegmenter seg;
        seg.setTrackIdentity("silverstone", "");
        feed(seg, same.samples());
        const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);
        CHECK(r.corners.size() == 1);
        if (!r.corners.empty()) {
            CHECK(r.corners[0].sampleCount == 80);
            CHECK(std::fabs(r.corners[0].durationSec - 7.8) < 1e-9);
            CHECK(r.corners[0].apexLatG.count == 2);
        }
    }
}

// ===========================================================================
// D. Track identity (spec 5.3.1)
// ===========================================================================
static void testTrackIdentity() {
    const std::string a = normaliseTrackId("Silverstone GP");
    CHECK(a == "silverstone_gp");
    CHECK(normaliseTrackId("silverstone_gp")  == a);
    CHECK(normaliseTrackId("Silverstone  GP ") == a);
    CHECK(normaliseTrackId("Silverstone-GP")   == a);
    CHECK(normaliseTrackId("SILVERSTONE/GP")   == a);
    // Layout qualifier in parentheses is dropped: layoutId distinguishes them.
    CHECK(normaliseTrackId("Silverstone (GP)") == "silverstone");

    // Placeholders must never become a pooling key.
    CHECK(normaliseTrackId("Unknown circuit") == "");
    CHECK(normaliseTrackId("N/A")             == "");
    CHECK(normaliseTrackId("")                == "");
    CHECK(isUnusableTrackId(normaliseTrackId("Unknown circuit")));
    CHECK(isUnusableTrackId(""));
    CHECK(!isUnusableTrackId(a));

    // Layout fingerprint: coarse buckets, so drift does not split a layout.
    const std::string l1 = deriveLayoutId(5000.0, 10.0);
    CHECK(!l1.empty());
    CHECK(deriveLayoutId(5004.0, 12.0) == l1);      // same bucket
    CHECK(deriveLayoutId(5200.0, 10.0) != l1);      // different length
    CHECK(deriveLayoutId(5000.0, 100.0) != l1);     // different heading
    // Wrap: 359 and 1 degrees are the same heading, not opposite ones.
    CHECK(deriveLayoutId(5000.0, 359.0) == deriveLayoutId(5000.0, 1.0));
    CHECK(deriveLayoutId(std::numeric_limits<double>::quiet_NaN(), 10.0) == "");
    CHECK(deriveLayoutId(5000.0, std::numeric_limits<double>::quiet_NaN()) == "");
    CHECK(deriveLayoutId(0.0, 10.0) == "");
}

// ===========================================================================
// E. Cross-lap pooling (spec 5.3.2)
// ===========================================================================
static void testCrossLapPooling() {
    CornerSegmenter seg;
    seg.setTrackIdentity("silverstone", "L500H0");

    typedef std::map<CornerKey, CornerStats> Pool;
    typedef std::map<CornerKey, int> Counts;
    Pool pool;
    Counts counts;
    double pooledDuration = 0.0;
    std::size_t pooledSamples = 0;

    for (int lap = 0; lap < 3; ++lap) {
        StreamBuilder sb;
        buildTwoCorners(sb);
        seg.reset();
        feed(seg, sb.samples());
        const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);
        CHECK(r.corners.size() == 2);
        for (std::size_t i = 0; i < r.corners.size(); ++i) {
            const CornerStats& c = r.corners[i];
            Pool::iterator it = pool.find(c.key);
            if (it == pool.end()) pool.insert(std::make_pair(c.key, c));
            else                  it->second.merge(c);
            ++counts[c.key];
            pooledDuration += c.durationSec;
            pooledSamples  += c.sampleCount;
        }
    }

    CHECK(pool.size() == 2);
    CHECK(counts.size() == 2);
    for (Counts::iterator it = counts.begin(); it != counts.end(); ++it)
        CHECK(it->second == 3);

    for (Pool::iterator it = pool.begin(); it != pool.end(); ++it) {
        CHECK(it->second.sampleCount == 120);
        CHECK(std::fabs(it->second.durationSec - 3.9 * 3.0) < 1e-9);
        // One apex sample per lap: the lap-to-lap spread survives pooling.
        CHECK(it->second.apexLatG.count == 3);
    }

    CHECK(std::fabs(pooledDuration - 23.4) < 1e-9);
    CHECK(pooledSamples == 240);

    // merge() must be a no-op across different corners, never an average.
    Pool::iterator a = pool.begin();
    Pool::iterator b = a; ++b;
    const CornerStats before = a->second;
    a->second.merge(b->second);
    CHECK(a->second.sampleCount == before.sampleCount);
    CHECK(std::fabs(a->second.durationSec - before.durationSec) < 1e-12);
    CHECK(a->second.apexLatG.count == before.apexLatG.count);

    // Pooled histogram statistics: stddev must survive merge(), which is why
    // VelocityHistogram carries sum/sumSq rather than only bins.
    VelocityHistogram h1, h2;
    h1.add(100.0); h1.add(-100.0);
    h2.add(100.0); h2.add(-100.0);
    const double single = h1.stdDev();
    h1.merge(h2);
    CHECK(std::fabs(h1.stdDev() - single) < 1e-9);
    CHECK(h1.totalCount == 4);

    // Pooled StatSummary extremes come from both sources.
    StatSummary s1, s2;
    s1.add(10.0); s1.add(20.0);
    s2.add(-5.0); s2.add(30.0);
    mergeStatSummary(s1, s2);
    CHECK(s1.count == 4);
    CHECK(std::fabs(s1.min - (-5.0)) < 1e-9);
    CHECK(std::fabs(s1.max - 30.0) < 1e-9);
    CHECK(std::fabs(s1.average() - 13.75) < 1e-9);

    // An empty source must not poison the extremes with +/-infinity.
    StatSummary empty;
    mergeStatSummary(s1, empty);
    CHECK(s1.count == 4);
    CHECK(std::fabs(s1.min - (-5.0)) < 1e-9);
}

// ===========================================================================
// F. Corner class boundaries (spec 5.2 Tier 3)
// ===========================================================================
static void testCornerClass() {
    const double lowMax = 0.50, highMin = 0.90;
    CHECK(classifyCornerClass(0.49, true,  lowMax, highMin) == CornerClass::LowLeft);
    CHECK(classifyCornerClass(0.50, true,  lowMax, highMin) == CornerClass::MediumLeft);
    CHECK(classifyCornerClass(0.89, false, lowMax, highMin) == CornerClass::MediumRight);
    CHECK(classifyCornerClass(0.90, false, lowMax, highMin) == CornerClass::HighRight);
    CHECK(classifyCornerClass(std::numeric_limits<double>::quiet_NaN(), true, lowMax, highMin)
          == CornerClass::Unknown);
    CHECK(std::string(cornerClassName(CornerClass::HighLeft)) == "HighLeft");
    CHECK(std::string(cornerClassName(CornerClass::Unknown)) == "Unknown");
}

// ===========================================================================
// G. Absent channels stay empty (spec 5.4 item 5)
// ===========================================================================
static void testAbsentChannels() {
    StreamBuilder sb;
    sb.straight(50);
    sb.corner(40, 0.80, 10.0, 90.0);
    sb.straight(50);
    // Builder never fills slip / brake torque / bumpstop / travel.
    CornerSegmenter seg;
    seg.setTrackIdentity("t", "L1H0");
    feed(seg, sb.samples());
    const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);
    CHECK(r.corners.size() == 1);
    if (r.corners.empty()) return;
    const CornerStats& c = r.corners[0];
    CHECK(c.wheelSlipLF.count == 0);
    CHECK(c.brakeTorqueLF.count == 0);
    CHECK(c.bumpStopLF.count == 0);
    CHECK(c.susTravelLF.count == 0);
    CHECK(c.damperLF.histogram.totalCount == 0);
    // Never a fabricated zero: absence must be distinguishable from a real 0.
    CHECK(c.wheelSlipLF.average() == 0.0);
    CHECK(c.arcLengthM > 0.0);
}

// ===========================================================================
// H. Direction cannot be inferred without steering
// ===========================================================================
static void testDirectionWithoutSteer() {
    StreamBuilder sb;
    sb.straight(50);
    sb.corner(40, 0.80, 0.0, 90.0);   // lateral load but no steering input
    sb.straight(50);
    CornerSegmenter seg;
    seg.setTrackIdentity("t", "L1H0");
    feed(seg, sb.samples());
    const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);
    CHECK(r.corners.size() == 1);
    if (r.corners.empty()) return;
    // Must be flagged, not silently defaulted to the struct's initial value.
    CHECK(r.corners[0].directionConflict == true);
}

// ===========================================================================
// I. Feature off by default (spec 12.1)
// ===========================================================================
static void testDisabledByDefault() {
    CHECK(g_thresholds.cornerEnabled == false);
    // A lap that never sees the segmenter must carry no corner evidence.
    LapStats lap;
    CHECK(lap.corners.empty());
    CHECK(lap.cornersAvailable() == false);
    CHECK(lap.trackId().empty());
    CHECK(lap.layoutId.empty());
    lap.trackName = "Silverstone GP";
    CHECK(lap.trackId() == "silverstone_gp");
    // Derived on demand, so a late trackName assignment cannot go stale.
    lap.trackName = "Spa-Francorchamps";
    CHECK(lap.trackId() == "spa_francorchamps");
}

// ===========================================================================
// J. Cross-lap pooling helper + evidence metadata (spec 5.3.2 / 6)
// ===========================================================================
static void testPoolAndEvidence() {
    StreamBuilder full;
    buildTwoCorners(full);
    StreamBuilder onlyFirst;
    onlyFirst.straight(100);
    onlyFirst.corner(40,  0.80,  10.0, 90.0);   // the left only
    onlyFirst.straight(100);

    std::vector<CornerStats> pooled;
    CornerTier tier = CornerTier::CharacterBucket;

    // Lap 1 has both corners; laps 2 and 3 only the first one.
    {
        CornerSegmenter seg;
        seg.setTrackIdentity("silverstone", "L500H0");
        feed(seg, full.samples());
        CHECK(poolCorners(pooled, seg.finalize(1000.0, 0.0).corners, tier));
    }
    for (int lap = 0; lap < 2; ++lap) {
        CornerSegmenter seg;
        seg.setTrackIdentity("silverstone", "L500H0");
        feed(seg, onlyFirst.samples());
        CHECK(poolCorners(pooled, seg.finalize(1000.0, 0.0).corners, tier));
    }

    CHECK(pooled.size() == 2);
    CHECK(tier == CornerTier::Geometric);

    CornerEvidenceOptions opts;
    const std::vector<CornerEvidence> ev = buildCornerEvidence(pooled, 3, opts);
    CHECK(ev.size() == 2);
    if (ev.size() != 2) return;

    // Sorted by key, so T1 comes first.
    CHECK(ev[0].key.sequenceIndex == 1);
    CHECK(ev[1].key.sequenceIndex == 2);

    // Time shares are a partition of the pooled corner time.
    CHECK(std::fabs((ev[0].timeShare + ev[1].timeShare) - 1.0) < 1e-9);
    // T1 is 3 laps of 3.9 s, T2 is 1 lap of 3.9 s.
    CHECK(std::fabs(ev[0].timeShare - 0.75) < 1e-9);
    CHECK(std::fabs(ev[1].timeShare - 0.25) < 1e-9);

    CHECK(ev[0].lapsObserved == 3);
    CHECK(ev[1].lapsObserved == 1);
    CHECK(ev[0].totalValidLaps == 3);

    // Class from mean |apex latG| against the passed-in bounds: 0.80 g is
    // medium, 0.90 g is exactly at the high boundary.
    CHECK(ev[0].cls == CornerClass::MediumLeft);
    CHECK(ev[1].cls == CornerClass::HighRight);

    // Spec 6: a corner seen in every valid lap and at least
    // cornerMinLapsReproduced is a tendency, not a one-off.
    CHECK(std::fabs(ev[0].confidence - 1.0) < 1e-9);
    CHECK(ev[0].caveats.empty());

    // A corner seen in 1 of 3 laps: reproduction factor 1/3, cross-lap factor
    // 1/3 -> 1/9, and it must be labelled as observed rather than a tendency.
    CHECK(std::fabs(ev[1].confidence - (1.0 / 9.0)) < 1e-9);
    CHECK(ev[1].caveats.size() == 1);
    CHECK(ev[1].caveats[0].find("observed in 1 of 3") != std::string::npos);

    // Non-geometric identity is inferred, so confidence is capped and the
    // caveat says the names may not match another session. Three laps so the
    // reproduction factor is already 1.0 and the cap is what bites.
    std::vector<CornerStats> tier3;
    StreamBuilder noPos;
    noPos.setPosition(false);
    buildTwoCorners(noPos);
    for (int lap = 0; lap < 3; ++lap) {
        CornerSegmenter seg;
        seg.setTrackIdentity("silverstone", "L500H0");
        feed(seg, noPos.samples());
        const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);
        CHECK(r.tier == CornerTier::CharacterBucket);
        CHECK(poolCorners(tier3, r.corners, tier));
    }
    CHECK(tier == CornerTier::CharacterBucket);
    const std::vector<CornerEvidence> ev3 = buildCornerEvidence(tier3, 3, opts);
    CHECK(ev3.size() == 2);
    if (ev3.size() == 2) {
        CHECK(std::fabs(ev3[0].confidence - opts.tier2ConfidenceCap) < 1e-12);
        CHECK(ev3[0].caveats.size() == 1);
        CHECK(ev3[0].caveats[0].find("identity inferred") != std::string::npos);
        CHECK(ev3[0].caveats[0].find("Tier 3") != std::string::npos);
        CHECK(ev3[0].key.tier == CornerTier::CharacterBucket);
        CHECK(ev3[0].lapsObserved == 3);
    }

    // Mixing identity tiers must refuse rather than emit two entries per corner.
    std::vector<CornerStats> mixed = pooled;
    CHECK(poolCorners(mixed, tier3, tier) == false);
    CHECK(mixed.size() == 2);

    // Empty input is not an error.
    std::vector<CornerStats> none;
    CHECK(poolCorners(none, std::vector<CornerStats>(), tier));
    CHECK(buildCornerEvidence(none, 0, opts).empty());
}

int main() {
    testSegmentationBasics();
    testRunAcceptance();
    testTierDegradation();
    testTrackIdentity();
    testCrossLapPooling();
    testCornerClass();
    testAbsentChannels();
    testDirectionWithoutSteer();
    testDisabledByDefault();
    testPoolAndEvidence();

    std::printf("corner_analysis: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
