// ---------------------------------------------------------------------------
// CornerSegmenter.h — Stage 2a corner segmentation (spec 5.2 / 5.4 / 12.2)
//
// Turns one lap's sample stream into per-track-corner evidence. Tier 1 keys
// corners geometrically so they align across laps; Tier 3 falls back to
// anonymous character buckets when the feed has no position data (AC EVO).
//
// INCLUDE ORDER: like CornerAnalysis.h, this header depends on types from
// MotecSetupAnalyzer.h (StatSummary, PhaseAccumulator, VelocityHistogram,
// DamperWheelStats, DrivingPhase, g_thresholds, CornerStats, deriveLayoutId)
// and is included from there, after those types are defined. Never include it
// directly from a .cpp.
//
// It deliberately does NOT reference LapStats: the caller owns LapStats and
// copies the Result into it. That keeps the segmenter testable in isolation
// and avoids a circular include.
// ---------------------------------------------------------------------------
#ifndef CORNER_SEGMENTER_H
#define CORNER_SEGMENTER_H

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

// One sample of the lap stream. Every field is optional: NaN means "this feed
// does not carry it" and the corresponding CornerStats member stays empty —
// StatSummary and friends ignore non-finite values, so nothing is guessed
// (spec 5.4 item 5).
struct CornerSample {
    double tSec     = NAN;
    double latG     = NAN;
    double yawDps   = NAN;
    double steerDeg = NAN;
    double speedKmh = NAN;
    double x = NAN, y = NAN, z = NAN;
    int    phase    = -1;      // DrivingPhase index; -1 = not classified
    double travelLF = NAN, travelRF = NAN, travelLR = NAN, travelRR = NAN;
    double slipLF   = NAN, slipRF   = NAN, slipLR   = NAN, slipRR   = NAN;
    double brakeTorqueLF = NAN, brakeTorqueRF = NAN, brakeTorqueLR = NAN, brakeTorqueRR = NAN;
    double bumpStopLF = NAN, bumpStopRF = NAN, bumpStopLR = NAN, bumpStopRR = NAN;
};

class CornerSegmenter {
public:
    struct Result {
        std::vector<CornerStats> corners;
        std::vector<std::string> caveats;
        CornerTier tier = CornerTier::CharacterBucket;
        // Samples were available but no corner-shaped run was found. Distinct
        // from "no samples at all", which is not an error (an out-lap is valid).
        bool noCornersDetected = false;
    };

    // Identity of the lap being segmented. An empty trackId forces Tier 3:
    // pooling corners of an unidentified track across sessions would be wrong.
    void setTrackIdentity(const std::string& trackId, const std::string& layoutId) {
        trackId_  = trackId;
        layoutId_ = layoutId;
    }

    // Call once per lap, at the lap boundary (spec 5.4 item 2: one sample
    // stream, so the segmenter must not be fed a second time).
    void reset() {
        buf_.clear();
        positionValid_   = false;
        bufferTruncated_ = false;
    }

    void addSample(const CornerSample& s) {
        if (buf_.size() >= kMaxSamples) {
            // Hard cap. A lap is bounded, so hitting this means the feed is
            // misbehaving; degrade with a caveat rather than grow unbounded
            // (spec 12.2 memory budget).
            bufferTruncated_ = true;
            return;
        }
        if (std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z))
            positionValid_ = true;
        buf_.push_back(s);
    }

    bool hasPosition() const { return positionValid_; }
    bool empty() const { return buf_.empty(); }

    // lapArcLengthM / startHeadingDeg come from LapGeometry, which the caller
    // owns; they only fill in a missing layout fingerprint.
    Result finalize(double lapArcLengthM, double startHeadingDeg) {
        Result r;
        if (buf_.size() < 2) return r;

        if (bufferTruncated_)
            r.caveats.push_back("corner buffer full - late corners may be missing");

        const std::vector<Run> runs = detectRuns();
        if (runs.empty()) {
            r.noCornersDetected = true;
            return r;
        }

        // Tier selection (spec 5.2). Geometric identity needs BOTH a position
        // stream and a usable track id.
        const bool geometric = positionValid_ && !trackId_.empty();
        r.tier = geometric ? CornerTier::Geometric : CornerTier::CharacterBucket;
        if (!geometric) {
            r.caveats.push_back(trackId_.empty()
                ? "no track identity - corners are anonymous character buckets (Tier 3)"
                : "no position data - corners are anonymous character buckets (Tier 3)");
        }

        std::vector<Draft> drafts;
        drafts.reserve(runs.size());
        for (const Run& run : runs) drafts.push_back(buildDraft(run));

        if (geometric) {
            const std::string layout = layoutId_.empty()
                ? deriveLayoutId(lapArcLengthM, startHeadingDeg) : layoutId_;
            // Order by distance from the start/finish line so sequenceIndex
            // means "3rd corner of the lap", not "3rd corner we detected".
            std::sort(drafts.begin(), drafts.end(),
                      [](const Draft& a, const Draft& b) {
                          return a.arcFromStart < b.arcFromStart;
                      });
            for (size_t i = 0; i < drafts.size(); ++i) {
                CornerKey& k = drafts[i].stats.key;
                k.trackId       = trackId_;
                k.layoutId      = layout;
                k.sequenceIndex = static_cast<int>(i) + 1;
                k.apexX         = drafts[i].apexX;
                k.apexZ         = drafts[i].apexZ;
                k.tier          = CornerTier::Geometric;
                k.cls           = classOf(drafts[i].stats);
                r.corners.push_back(drafts[i].stats);
            }
        } else {
            // Tier 3: merge runs into one entry per corner character. Keying on
            // the class (sequenceIndex -1, zero apex, per spec 5.3) is what
            // makes CornerStats::merge() accept them.
            for (size_t i = 0; i < drafts.size(); ++i) {
                CornerStats& c = drafts[i].stats;
                c.key.trackId = trackId_;
                c.key.cls     = classOf(c);
                c.key.tier    = CornerTier::CharacterBucket;
                bool merged = false;
                for (size_t j = 0; j < r.corners.size(); ++j) {
                    if (r.corners[j].key.cls == c.key.cls) {
                        r.corners[j].merge(c);
                        merged = true;
                        break;
                    }
                }
                if (!merged) r.corners.push_back(c);
            }
            std::sort(r.corners.begin(), r.corners.end(),
                      [](const CornerStats& a, const CornerStats& b) {
                          return a.key.cls < b.key.cls;
                      });
        }
        return r;
    }

private:
    // 400 s at 10 Hz. Bounded by g_thresholds.maxLapDurationSec; see addSample.
    static const size_t kMaxSamples = 4000;

    struct Run {
        double startSec = 0.0;
        double endSec   = 0.0;
        size_t first    = 0;   // index into buf_
        size_t last     = 0;
        double arcFromStart = 0.0;
    };

    // CornerStats plus the apex position the caller needs for the key. Apex
    // position is deliberately NOT stored in CornerStats (spec 5.3 keeps it in
    // CornerKey only), so it lives here.
    struct Draft {
        CornerStats stats;
        int    apexX = 0, apexZ = 0;
        double arcFromStart = 0.0;
    };

    std::string trackId_, layoutId_;
    std::vector<CornerSample> buf_;
    bool positionValid_   = false;
    bool bufferTruncated_ = false;

    static CornerClass classOf(const CornerStats& c) {
        return classifyCornerClass(c.meanAbsApexLatG(), c.isLeftHander,
                                   g_thresholds.cornerLowLatGClassMax,
                                   g_thresholds.cornerHighLatGClassMin);
    }

    static double sq(double v) { return v * v; }

    // A corner is a run of |latG| > cornerLatGMin. A dip below the threshold
    // shorter than cornerMergeGapSec does not end the run (sensor chatter, a
    // brief lift); a longer dip does. endSec only advances while above the
    // threshold, so a run never includes trailing below-threshold samples.
    std::vector<Run> detectRuns() const {
        std::vector<Run> runs;
        const double thr = g_thresholds.cornerLatGMin;
        if (!std::isfinite(thr) || thr <= 0.0) return runs;

        // Cumulative arc length per sample, for corner ordering. Computed once
        // here so finalize() stays linear in the number of samples (spec 12.2).
        std::vector<double> cumArc(buf_.size(), 0.0);
        if (positionValid_) {
            double arc = 0.0;
            bool   havePrev = false;
            double px = 0.0, py = 0.0, pz = 0.0;
            for (size_t i = 0; i < buf_.size(); ++i) {
                const CornerSample& s = buf_[i];
                if (std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z)) {
                    if (havePrev)
                        arc += std::sqrt(sq(s.x - px) + sq(s.y - py) + sq(s.z - pz));
                    px = s.x; py = s.y; pz = s.z;
                    havePrev = true;
                }
                cumArc[i] = arc;
            }
        }

        bool inRun = false;
        Run  current;
        for (size_t i = 0; i < buf_.size(); ++i) {
            const double g = buf_[i].latG;
            if (!std::isfinite(g)) continue;   // unclassifiable: neither opens nor closes

            if (std::fabs(g) > thr) {
                if (!inRun) {
                    inRun = true;
                    current    = Run();
                    current.startSec     = buf_[i].tSec;
                    current.first        = i;
                    current.arcFromStart = cumArc[i];
                }
                current.endSec = buf_[i].tSec;
                current.last   = i;
            } else if (inRun) {
                if (buf_[i].tSec - current.endSec >= g_thresholds.cornerMergeGapSec) {
                    if (keepRun(current)) runs.push_back(current);
                    inRun = false;
                }
            }
        }
        if (inRun && keepRun(current)) runs.push_back(current);
        return runs;
    }

    bool keepRun(const Run& run) const {
        const double duration = run.endSec - run.startSec;
        if (!std::isfinite(duration) || duration < g_thresholds.cornerMinDurationSec)
            return false;
        const std::size_t samples = run.last - run.first + 1;
        return samples >= static_cast<std::size_t>(g_thresholds.cornerMinSamples);
    }

    Draft buildDraft(const Run& run) const {
        Draft d;
        CornerStats& c = d.stats;
        c.startTimeSec = run.startSec;
        c.endTimeSec   = run.endSec;
        c.durationSec  = run.endSec - run.startSec;

        double apexAbsLatG = 0.0;
        double apexLatG    = NAN;
        double apexX = NAN, apexZ = NAN;
        int  leftVotes = 0, rightVotes = 0;
        bool haveArc = false;
        double px = 0.0, py = 0.0, pz = 0.0;
        double lastSpeedKmh = NAN;
        const double steerMinCornering = g_thresholds.steerMinCornering;

        for (size_t i = run.first; i <= run.last; ++i) {
            const CornerSample& s = buf_[i];
            ++c.sampleCount;

            if (std::isfinite(s.latG) && std::fabs(s.latG) > apexAbsLatG) {
                apexAbsLatG = std::fabs(s.latG);
                apexLatG    = s.latG;
                apexX       = s.x;
                apexZ       = s.z;
            }
            if (std::isfinite(s.speedKmh)) {
                if (!std::isfinite(c.minSpeedKmh) || s.speedKmh < c.minSpeedKmh)
                    c.minSpeedKmh = s.speedKmh;
                lastSpeedKmh = s.speedKmh;
            }
            if (std::isfinite(s.steerDeg) && std::fabs(s.steerDeg) > steerMinCornering) {
                // Same sign convention as PhaseAccumulator::add(): steer > 0 = left.
                if (s.steerDeg > 0.0) ++leftVotes; else ++rightVotes;
            }

            if (s.phase >= 0 && s.phase < kDrivingPhaseCount) {
                c.phases[s.phase].add(s.latG, s.steerDeg, s.yawDps);
                if (s.phase == static_cast<int>(DrivingPhase::MidCorner))
                    c.phases[s.phase].addWheelSlipFront(finitePairMean(s.slipLF, s.slipRF));
            }

            c.brakeTorqueLF.add(s.brakeTorqueLF);
            c.brakeTorqueRF.add(s.brakeTorqueRF);
            c.brakeTorqueLR.add(s.brakeTorqueLR);
            c.brakeTorqueRR.add(s.brakeTorqueRR);
            c.wheelSlipLF.add(s.slipLF);
            c.wheelSlipRF.add(s.slipRF);
            c.wheelSlipLR.add(s.slipLR);
            c.wheelSlipRR.add(s.slipRR);
            c.bumpStopLF.add(s.bumpStopLF);
            c.bumpStopRF.add(s.bumpStopRF);
            c.bumpStopLR.add(s.bumpStopLR);
            c.bumpStopRR.add(s.bumpStopRR);
            c.susTravelLF.add(s.travelLF);
            c.susTravelRF.add(s.travelRF);
            c.susTravelLR.add(s.travelLR);
            c.susTravelRR.add(s.travelRR);
            c.damperLF.addSample(s.travelLF, s.tSec);
            c.damperRF.addSample(s.travelRF, s.tSec);
            c.damperLR.addSample(s.travelLR, s.tSec);
            c.damperRR.addSample(s.travelRR, s.tSec);

            if (std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z)) {
                if (haveArc) {
                    const double seg = std::sqrt(sq(s.x - px) + sq(s.y - py) + sq(s.z - pz));
                    c.arcLengthM = std::isfinite(c.arcLengthM) ? c.arcLengthM + seg : seg;
                }
                px = s.x; py = s.y; pz = s.z;
                haveArc = true;
            }
        }

        // One apex sample per corner per lap, so pooling across laps keeps the
        // lap-to-lap spread that spec 6 confidence needs (spec 5.3.2).
        c.apexLatG.add(apexLatG);
        c.exitSpeed.add(lastSpeedKmh);

        // Dominant steering direction. When steering never exceeded the
        // cornering threshold the corner cannot be called left or right, so
        // flag it rather than let the default stand as if it were measured.
        if (leftVotes + rightVotes > 0) c.isLeftHander = leftVotes > rightVotes;
        else                             c.directionConflict = true;

        if (std::isfinite(apexX) && std::isfinite(apexZ)) {
            d.apexX = static_cast<int>(std::lround(apexX));
            d.apexZ = static_cast<int>(std::lround(apexZ));
        }
        d.arcFromStart = run.arcFromStart;
        return d;
    }

    // Mean of the finite front-axle slip values; NaN when neither is present.
    static double finitePairMean(double a, double b) {
        const bool fa = std::isfinite(a), fb = std::isfinite(b);
        if (fa && fb) return 0.5 * (a + b);
        if (fa) return a;
        if (fb) return b;
        return NAN;
    }
};

#endif  // CORNER_SEGMENTER_H
