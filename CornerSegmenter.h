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
#include <cstdio>
#include <cstdlib>
#include <limits>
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
                k.tier          = CornerTier::Geometric;
                // k.cls stays Unknown on purpose: the character bucket is a
                // measurement, not identity, and buildCornerEvidence() derives
                // it from the pooled data. apexArcM was set by buildDraft().
                r.corners.push_back(drafts[i].stats);
            }
        } else {
            // Tier 3: merge runs into one entry per corner character. Keying on
            // the class (sequenceIndex -1, per spec 5.3) is what makes
            // CornerStats::merge() accept them.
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

    // CornerStats plus the apex position the caller needs. The apex's along-lap
    // arc position is deliberately NOT in the key (spec 5.3.1) - it lives on
    // CornerStats::apexArcM, where poolCorners() can compare it.
    struct Draft {
        CornerStats stats;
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

    // Segmentation is peak-based, not threshold-crossing based.
    //
    // A corner is a local maximum of the smoothed |latG| trace. Threshold
    // crossing cannot work here: between two adjacent corners the trace sits
    // within a few hundredths of the threshold, so whether they read as one run
    // or two flips from lap to lap, and a merged run's apex then lands between
    // the two real corners. Measured on a real AMS2 file, that made the number
    // of detected corners vary from 7 to 14 on a 14-corner lap, which no amount
    // of matching tolerance can recover. The corner count is now the number of
    // peaks, which does not depend on where the trace happens to sit between
    // them.
    //
    // Steps: smooth |latG| over cornerSmoothSec so plateau noise cannot create
    // peaks; take local maxima (a plateau yields one, at its centroid); drop
    // peaks below cornerLatGMin; merge peaks that are closer than
    // cornerMergeGapSec in time, or whose separating saddle is less than
    // cornerPeakProminenceMin below the smaller peak (same physical corner);
    // finally give each peak a run whose edges are the saddles shared with its
    // neighbouring peaks, walked inward to cornerLatGReleaseMin.
    std::vector<Run> detectRuns() const {
        std::vector<Run> runs;
        const size_t n = buf_.size();
        if (n < 2) return runs;

        const double thr = g_thresholds.cornerLatGMin;
        if (!std::isfinite(thr) || thr <= 0.0) return runs;
        double rel = g_thresholds.cornerLatGReleaseMin;
        if (!std::isfinite(rel) || rel <= 0.0 || rel >= thr) rel = thr;

        // Cumulative arc length per sample, for corner ordering. Computed once
        // here so finalize() stays linear in the number of samples (spec 12.2).
        std::vector<double> cumArc(n, 0.0);
        if (positionValid_) {
            double arc = 0.0;
            bool   havePrev = false;
            double px = 0.0, py = 0.0, pz = 0.0;
            for (size_t i = 0; i < n; ++i) {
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

        // --- 1. smoothed |latG| -------------------------------------------------
        // A moving average, NaN-aware: a missing sample must not poison the
        // window, and a window with no finite sample stays NaN.
        std::vector<double> sm(n, NAN);
        {
            double dt = 0.0;
            double span = 0.0;
            int    gaps = 0;
            double prev = NAN;
            for (size_t i = 0; i < n; ++i) {
                if (!std::isfinite(buf_[i].tSec)) continue;
                if (std::isfinite(prev)) { span += buf_[i].tSec - prev; ++gaps; }
                prev = buf_[i].tSec;
            }
            if (gaps > 0 && span > 0.0) dt = span / gaps;
            size_t w = 0;
            if (std::isfinite(dt) && dt > 0.0 &&
                std::isfinite(g_thresholds.cornerSmoothSec)) {
                // cornerSmoothSec is the TOTAL window width, so half of it
                // extends either side of the sample.
                const double raw = g_thresholds.cornerSmoothSec / dt;
                if (raw > 2.0) w = static_cast<size_t>(raw * 0.5 + 0.5);
            }
            if (w > 100) w = 100;   // bounded work (spec 12.2)

            for (size_t i = 0; i < n; ++i) {
                const size_t lo = (i > w) ? (i - w) : 0;
                const size_t hi = (n - 1 - i > w) ? (i + w) : (n - 1);
                double sum = 0.0;
                int    cnt = 0;
                for (size_t j = lo; j <= hi; ++j) {
                    const double g = buf_[j].latG;
                    if (std::isfinite(g)) { sum += std::fabs(g); ++cnt; }
                }
                if (cnt > 0) sm[i] = sum / cnt;
            }
        }

        // --- 2. local maxima ----------------------------------------------------
        // Slope-sign changes, so a flat top yields exactly one peak at its
        // centroid rather than one per ripple. eps keeps float noise out.
        std::vector<size_t> peaks;
        {
            const double eps = 1e-9;
            int lastSign = 0;
            for (size_t i = 1; i < n; ++i) {
                if (!std::isfinite(sm[i]) || !std::isfinite(sm[i - 1])) continue;
                const double d = sm[i] - sm[i - 1];
                const int s = (d > eps) ? 1 : ((d < -eps) ? -1 : 0);
                if (s == 0) continue;                       // flat: carry the slope
                if (lastSign > 0 && s < 0) {
                    size_t p = i - 1, back = 0;
                    while (p > 0 && back < 200 && std::isfinite(sm[p - 1]) &&
                           std::fabs(sm[p - 1] - sm[i - 1]) <= eps) { --p; ++back; }
                    peaks.push_back(p + back / 2);
                }
                lastSign = s;
            }
        }

        // --- 3. peaks that never reach the corner threshold are not corners -----
        for (size_t k = 0; k < peaks.size();) {
            if (!(sm[peaks[k]] >= thr)) peaks.erase(peaks.begin() + k);
            else ++k;
        }

        // --- 4. merge peaks that are the same physical corner -------------------
        // Two peaks are one corner unless the load between them drops by at
        // least cornerPeakProminenceMin from the smaller peak, or they are less
        // than cornerMergeGapSec apart in time.
        {
            double prom = g_thresholds.cornerPeakProminenceMin;
            if (!std::isfinite(prom) || prom < 0.0) prom = 0.0;
            bool merged = true;
            while (merged && peaks.size() > 1) {
                merged = false;
                for (size_t k = 0; k + 1 < peaks.size(); ++k) {
                    const size_t lo = peaks[k], hi = peaks[k + 1];
                    double sv = sm[lo];
                    for (size_t j = lo; j <= hi; ++j)
                        if (std::isfinite(sm[j]) && sm[j] < sv) sv = sm[j];
                    const double lower = (sm[lo] < sm[hi]) ? sm[lo] : sm[hi];
                    bool tooClose = false;
                    if (std::isfinite(g_thresholds.cornerMergeGapSec))
                        tooClose = buf_[hi].tSec - buf_[lo].tSec
                                 < g_thresholds.cornerMergeGapSec;
                    if (tooClose || (lower - sv) < prom) {
                        peaks.erase(peaks.begin() + (sm[lo] >= sm[hi] ? k + 1 : k));
                        merged = true;
                        break;
                    }
                }
            }
        }

        // --- 5. one run per peak, bounded by the shared saddles -----------------
        for (size_t k = 0; k < peaks.size(); ++k) {
            const size_t pk = peaks[k];
            size_t first, last;

            if (k > 0) {
                const size_t lo = peaks[k - 1];
                size_t s = lo; double v = sm[lo];
                for (size_t j = lo; j <= pk; ++j)
                    if (std::isfinite(sm[j]) && sm[j] < v) { v = sm[j]; s = j; }
                first = s;
                while (first < pk && !(std::isfinite(sm[first]) && sm[first] >= rel)) ++first;
            } else {
                first = pk;
                while (first > 0 && std::isfinite(sm[first - 1]) && sm[first - 1] >= rel)
                    --first;
            }

            if (k + 1 < peaks.size()) {
                const size_t hi = peaks[k + 1];
                size_t s = pk; double v = sm[pk];
                for (size_t j = pk; j <= hi; ++j)
                    if (std::isfinite(sm[j]) && sm[j] < v) { v = sm[j]; s = j; }
                last = s;
                while (last > pk && !(std::isfinite(sm[last]) && sm[last] >= rel)) --last;
            } else {
                last = pk;
                while (last + 1 < n && std::isfinite(sm[last + 1]) && sm[last + 1] >= rel)
                    ++last;
            }

            if (last < first) continue;
            Run r;
            r.first        = first;
            r.last         = last;
            r.startSec     = buf_[first].tSec;
            r.endSec       = buf_[last].tSec;
            r.arcFromStart = cumArc[first];
            if (keepRun(r)) runs.push_back(r);
        }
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

        // Apex: peak |latG| for the magnitude, but the CENTROID of the samples
        // near that peak for the along-lap position. On a long corner the load
        // plateaus, so the single max-latG sample lands in a different place
        // every lap (measured up to 68 m of drift on T8 of a real AMS2 file),
        // which broke cross-lap matching. Averaging the arc position of every
        // sample within 90% of the peak is stable and still means "mid-corner".
        double apexAbsLatG = 0.0;
        double apexLatG    = NAN;
        double apexArcM    = NAN;
        for (size_t i = run.first; i <= run.last; ++i) {
            const double g = buf_[i].latG;
            if (std::isfinite(g) && std::fabs(g) > apexAbsLatG) apexAbsLatG = std::fabs(g);
        }
        if (apexAbsLatG > 0.0) {
            const double cut  = apexAbsLatG * 0.90;
            double sumArc = 0.0, sumG = 0.0;
            int    votes = 0;
            double arcInRun = 0.0;
            double px = 0.0, py = 0.0, pz = 0.0;
            bool   havePrev = false;
            for (size_t i = run.first; i <= run.last; ++i) {
                const CornerSample& s = buf_[i];
                if (std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z)) {
                    if (havePrev)
                        arcInRun += std::sqrt(sq(s.x - px) + sq(s.y - py) + sq(s.z - pz));
                    px = s.x; py = s.y; pz = s.z;
                    havePrev = true;
                }
                const double g = s.latG;
                if (std::isfinite(g) && std::fabs(g) >= cut) {
                    sumArc += run.arcFromStart + arcInRun;
                    sumG   += g;
                    ++votes;
                }
            }
            if (votes > 0) {
                apexArcM = sumArc / votes;
                // Report the signed peak, not the mean: the mean would shrink
                // toward zero if a corner ever straddled a direction change.
                apexLatG = (sumG >= 0.0) ? apexAbsLatG : -apexAbsLatG;
            }
        }

        int  leftVotes = 0, rightVotes = 0;
        bool haveArc = false;
        double arcInRun = 0.0;
        double px = 0.0, py = 0.0, pz = 0.0;
        double lastSpeedKmh = NAN;
        const double steerMinCornering = g_thresholds.steerMinCornering;

        for (size_t i = run.first; i <= run.last; ++i) {
            const CornerSample& s = buf_[i];
            ++c.sampleCount;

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
                    arcInRun    += seg;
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

        // Tier 3 has no position stream, so there is no along-lap position to
        // report; leaving it NaN keeps "apexArcM is finite" equivalent to
        // "geometric identity was available".
        c.apexArcM = positionValid_ ? apexArcM
                                    : std::numeric_limits<double>::quiet_NaN();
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
