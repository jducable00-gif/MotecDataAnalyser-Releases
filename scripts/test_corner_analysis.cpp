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

    // Runs are saddle-bounded, and the |latG| trace is smoothed over
    // g_thresholds.cornerSmoothSec before peaks are found, so a run's edges
    // land slightly OUTSIDE the plateau that produced it (measured: 9.5..14.3
    // for a 10.0..13.9 plateau). What is load-bearing is that each run
    // brackets its plateau, that the runs do not overlap, and that they are
    // ordered along the lap -- not the exact edge samples, which are a
    // function of the smoothing window.
    CHECK(c0.startTimeSec < 10.0);
    CHECK(c0.endTimeSec   > 13.9);
    CHECK(c0.sampleCount  > 40);
    CHECK(c1.startTimeSec < 24.0);
    CHECK(c1.endTimeSec   > 27.9);
    CHECK(c1.sampleCount  > 40);
    CHECK(c0.durationSec  > 3.9);
    CHECK(c0.endTimeSec   <= c1.startTimeSec);   // runs never overlap

    // steer > 0 is left, matching PhaseAccumulator::add().
    CHECK(c0.isLeftHander == true);
    CHECK(c1.isLeftHander == false);
    CHECK(c0.directionConflict == false);

    // Apex is the centroid of the near-peak samples; sign carries direction.
    CHECK(c0.apexLatG.count == 1);
    CHECK(std::fabs(c0.apexLatG.max - 0.80) < 1e-9);
    CHECK(std::fabs(c1.apexLatG.max - (-0.90)) < 1e-9);
    CHECK(std::fabs(c0.meanAbsApexLatG() - 0.80) < 1e-9);

    // Slowest sample inside the corner, not the lap minimum.
    CHECK(std::fabs(c0.minSpeedKmh - 90.0) < 1e-9);
    CHECK(std::fabs(c1.minSpeedKmh - 70.0) < 1e-9);

    // Identity: 1-based sequence, caller-supplied layout, non-zero apex arc.
    CHECK(c0.key.sequenceIndex == 1);
    CHECK(c1.key.sequenceIndex == 2);
    CHECK(c0.key.trackId == "silverstone");
    CHECK(c0.key.layoutId == "L500H0");
    CHECK(c0.key.tier == CornerTier::Geometric);
    // The apex's along-lap position is identity-adjacent but lives on the
    // stats, not the key (spec 5.3.1).
    CHECK(std::isfinite(c0.apexArcM) && c0.apexArcM > 0.0);
    CHECK(c1.apexArcM > c0.apexArcM);     // ordered along the lap
    // Tier 1 keys of one layout are deliberately coarse-identical: deciding
    // which physical corner they are is poolCorners()'s job.
    CHECK(c0.key.sameIdentityAs(c1.key));
    CHECK(!(c0.key < c1.key) && !(c1.key < c0.key));
    CHECK(c0.key.isValid());

    // Arc length within the corner. The plateau alone is 40 samples at
    // 90 km/h = 25 m/s * 3.9 s = 97.5 m; the saddle-bounded run is wider and
    // its extra samples are on the (faster) straight, so it must exceed that.
    CHECK(c0.arcLengthM > 97.5);

    // Time shares (computed by the caller from durationSec) must sum to 1.
    const double total = c0.durationSec + c1.durationSec;
    const double s0 = c0.durationSec / total;
    const double s1 = c1.durationSec / total;
    CHECK(std::fabs(s0 + s1 - 1.0) < 1e-12);
    CHECK(s0 > 0.0 && s0 < 1.0);
}

// ===========================================================================
// B. Peak merging (gap and prominence), minimum duration and minimum samples
// ===========================================================================
static void testRunAcceptance() {
    // Two plateaus separated by a dip shorter than the smoothing window: the
    // dip is smoothed away, so there is only one peak and one corner.
    {
        StreamBuilder sb;
        sb.straight(50);
        sb.corner(40, 0.80, 10.0, 90.0);
        sb.straight(5);                       // 0.5 s, well inside cornerSmoothSec
        sb.corner(40, 0.80, 10.0, 90.0);
        sb.straight(50);
        CornerSegmenter seg;
        seg.setTrackIdentity("t", "L1H0");
        feed(seg, sb.samples());
        const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);
        CHECK(r.corners.size() == 1);
        // Both plateaus (80 samples) are inside the single run.
        if (!r.corners.empty()) CHECK(r.corners[0].sampleCount > 80);
    }

    // Dip long enough to survive smoothing: two peaks, two corners.
    {
        StreamBuilder sb;
        sb.straight(50);
        sb.corner(40, 0.80, 10.0, 90.0);
        sb.straight(15);                      // 1.5 s of near-zero latG
        sb.corner(40, 0.80, 10.0, 90.0);
        sb.straight(50);
        CornerSegmenter seg;
        seg.setTrackIdentity("t", "L1H0");
        feed(seg, sb.samples());
        CHECK(seg.finalize(1000.0, 0.0).corners.size() == 2);
    }

    // A valley long in TIME but shallow: the two peaks are separated by less
    // than cornerPeakProminenceMin, so they merge. This is the mechanism that
    // replaces the old fixed merge-gap timer -- a real corner complex has a
    // long but shallow valley between its apexes, and must stay one corner.
    {
        StreamBuilder sb;
        sb.straight(50);
        sb.corner(40, 0.80, 10.0, 90.0);
        for (int i = 0; i < 20; ++i) sb.corner(1, 0.55, 6.0, 92.0);   // 2.0 s valley
        sb.corner(40, 0.82, 11.0, 95.0);
        sb.straight(50);
        CornerSegmenter seg;
        seg.setTrackIdentity("t", "L1H0");
        feed(seg, sb.samples());
        const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);
        CHECK(r.corners.size() == 1);
        if (!r.corners.empty()) {
            CHECK(r.corners[0].sampleCount > 100);
            // One merged corner contributes exactly one apex sample.
            CHECK(r.corners[0].apexLatG.count == 1);
        }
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
    // cornerMinSamples is raised so the check is about sample COUNT, not about
    // how far smoothing widens a run.
    {
        const int savedMinSamples = g_thresholds.cornerMinSamples;
        g_thresholds.cornerMinSamples = 200;
        StreamBuilder sb;
        sb.straight(50);
        sb.corner(40, 0.80, 10.0, 90.0);      // 3.9 s >> cornerMinDurationSec
        sb.straight(50);
        CornerSegmenter seg;
        seg.setTrackIdentity("t", "L1H0");
        feed(seg, sb.samples());
        const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);
        CHECK(r.corners.empty());
        g_thresholds.cornerMinSamples = savedMinSamples;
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
            CHECK(r.corners[0].key.cls == CornerClass::MediumLeft);
            CHECK(r.corners[1].key.cls == CornerClass::HighRight);
            // Tier 3 has no along-lap ordering, so no apex position either.
            CHECK(!std::isfinite(r.corners[0].apexArcM));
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
            CHECK(r.corners[0].sampleCount > 80);
            CHECK(r.corners[0].durationSec > 7.8);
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
    // The real-world case that forced the per-session latch: on one 22-lap
    // AMS2 session, per-lap geometry spans 6445..6481 m and -116.57..-88.26
    // deg. No bucket coarse enough to keep those together would still tell two
    // layouts apart, so per-lap fingerprinting is unusable by construction and
    // parseMotecLd latches one fingerprint per session instead.
    CHECK(deriveLayoutId(6445.0, -116.57) != deriveLayoutId(6481.0, -88.26));
    // What the latch then guarantees: reuse of one value is trivially stable.
    const std::string latched = deriveLayoutId(6463.0, -102.4);
    CHECK(!latched.empty());
    CHECK(deriveLayoutId(6463.0, -102.4) == latched);

    // Out-laps and pit laps must never define the fingerprint.
    CHECK(isLayoutLengthPlausible(47.9) == false);
    CHECK(isLayoutLengthPlausible(6463.0) == true);
    CHECK(isLayoutLengthPlausible(std::numeric_limits<double>::quiet_NaN()) == false);

    CHECK(deriveLayoutId(std::numeric_limits<double>::quiet_NaN(), 10.0) == "");
    CHECK(deriveLayoutId(5000.0, std::numeric_limits<double>::quiet_NaN()) == "");
    CHECK(deriveLayoutId(0.0, 10.0) == "");
}

// ===========================================================================
// E. Cross-lap pooling (spec 5.3.2)
// ===========================================================================
// Pooling goes through poolCorners(): Tier 1 keys are coarse-identical, so
// "which entry does this lap corner belong to" is decided by apex proximity,
// not by key equality. A std::map keyed on CornerKey can no longer express
// that (all Tier 1 keys of one layout are equivalent) - which is itself the
// point of the design change.
static void testCrossLapPooling() {
    std::vector<CornerStats> pool;
    CornerTier tier = CornerTier::CharacterBucket;
    double pooledDuration = 0.0;
    std::size_t pooledSamples = 0;
    int observed[2] = { 0, 0 };

    for (int lap = 0; lap < 3; ++lap) {
        StreamBuilder sb;
        buildTwoCorners(sb);
        CornerSegmenter seg;
        seg.setTrackIdentity("silverstone", "L500H0");
        feed(seg, sb.samples());
        const CornerSegmenter::Result r = seg.finalize(1000.0, 0.0);
        CHECK(r.corners.size() == 2);
        CHECK(poolCorners(pool, r.corners, tier));
        for (std::size_t i = 0; i < r.corners.size(); ++i) {
            pooledDuration += r.corners[i].durationSec;
            pooledSamples  += r.corners[i].sampleCount;
        }
    }

    CHECK(pool.size() == 2);
    CHECK(tier == CornerTier::Geometric);
    for (std::size_t i = 0; i < pool.size(); ++i) {
        CHECK(pool[i].sampleCount > 120);
        CHECK(pool[i].durationSec > 3.9 * 3.0);
        // One apex sample per lap: the lap-to-lap spread survives pooling.
        CHECK(pool[i].apexLatG.count == 3);
        CHECK(pool[i].key.sequenceIndex >= 1);
        ++observed[pool[i].key.sequenceIndex - 1];
    }
    CHECK(observed[0] == 1 && observed[1] == 1);

    CHECK(pooledDuration > 23.4);
    CHECK(pooledSamples > 240);

    // The same three laps with the apex positions shifted by ~11 m each (a
    // different length out-lap, i.e. real lap-to-lap drift) must still pool to
    // two. This is the behaviour the old whole-metre apex coordinates could
    // never deliver.
    {
        std::vector<CornerStats> jittered;
        CornerTier t2 = CornerTier::CharacterBucket;
        for (int lap = 0; lap < 3; ++lap) {
            StreamBuilder sb;
            sb.straight(100 + lap * 2);      // shifts both corners along the lap
            sb.corner(40,  0.80,  10.0, 90.0);
            sb.straight(100);
            sb.corner(40, -0.90, -12.0, 70.0);
            sb.straight(100);                // peak detection needs a descent after
            CornerSegmenter seg;             // the last plateau to find its peak
            seg.setTrackIdentity("silverstone", "L500H0");
            feed(seg, sb.samples());
            CHECK(poolCorners(jittered, seg.finalize(1000.0, 0.0).corners, t2));
        }
        CHECK(jittered.size() == 2);
        for (std::size_t i = 0; i < jittered.size(); ++i)
            CHECK(jittered[i].apexLatG.count == 3);

        // ...but the tolerance is the ONLY thing separating the two corners of
        // one layout now, so it has to be honoured. Same drifting laps with a
        // tolerance far below the inter-corner spacing must split them.
        std::vector<CornerStats> tight;
        CornerTier t3 = CornerTier::CharacterBucket;
        for (int lap = 0; lap < 3; ++lap) {
            StreamBuilder sb;
            sb.straight(100 + lap * 2);
            sb.corner(40,  0.80,  10.0, 90.0);
            sb.straight(100);
            sb.corner(40, -0.90, -12.0, 70.0);
            sb.straight(100);
            CornerSegmenter seg;
            seg.setTrackIdentity("silverstone", "L500H0");
            feed(seg, sb.samples());
            CHECK(poolCorners(tight, seg.finalize(1000.0, 0.0).corners, t3, 1.0));
        }
        CHECK(tight.size() == 6);
    }

    // merge() refuses across layouts. It no longer guards against merging two
    // corners of the SAME layout (poolCorners does that), so the guard that
    // remains is the one that still means something.
    {
        CornerStats a, b;
        a.key.trackId = "silverstone"; a.key.layoutId = "L50H0";
        a.key.tier = CornerTier::Geometric;
        a.sampleCount = 10; a.durationSec = 1.0; a.apexLatG.add(0.8);
        b = a;
        b.key.layoutId = "L51H0";
        b.sampleCount = 20; b.durationSec = 2.0; b.apexLatG.add(1.5);
        a.merge(b);
        CHECK(a.sampleCount == 10);
        CHECK(std::fabs(a.durationSec - 1.0) < 1e-12);
        CHECK(a.apexLatG.count == 1);
        b.key.layoutId = a.key.layoutId;
        a.merge(b);
        CHECK(a.sampleCount == 30);
    }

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
    // T1 is 3 laps, T2 is 1 lap, and the two runs are within a fraction of a
    // second of each other, so the split is ~3:1. It is not EXACTLY 3:1
    // because saddle-bounded runs are not equal width.
    CHECK(std::fabs(ev[0].timeShare - 0.75) < 0.05);
    CHECK(std::fabs(ev[1].timeShare - 0.25) < 0.05);
    CHECK(ev[0].timeShare > ev[1].timeShare * 2.5);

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
