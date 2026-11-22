# Stage 2 — Corner Behaviour & Lap Tendency

## Status

**Authoritative.** This document supersedes the four ATNAS documents in this folder:

- `Motec_data_analyser_Consolidated_Master_Implementation_Package.md`
- `Motec_data_analyser_Math_Model_Spec.md`
- `Motec_data_analyser_API_Contracts.md`
- `Motec_data_analyser_SQL_Schema.md`

Those remain on disk for history. Nothing in them is a requirement. See §9 for what was
dropped and why.

Terminology fixed by this document: **corner = a track corner** (Turn 1, Turn 2, …).
The word "corner" must **not** be used for a wheel position. See §4.

### Implementation readiness

| Stage | Ready? | Blocking work |
|---|---|---|
| **2a** | **Yes** — codeable as written | none beyond the steps listed in §12 |
| **2b** | **No** | author the ~40-row `parameterInteractions` table (§8.1); calibrate `netRecommendationMin` (§11) |
| **2c** | No | depends on 2b output |

The anti-roll-bar polarity question that blocked 2b is **resolved** — the catalog was inverted
and has been corrected (§8.1). What remains for 2b is content authoring, not design: the
two-sided parameter table over the full 20-parameter scope.

---

# 1. Mission

Answer one question:

> *Given that the car has exactly one setup for the whole lap, what single setup change
> produces the best net result across all corners of this track?*

The current app averages valid laps and reports a single tendency. That average mixes a
hairpin entry with a fast sweeper exit, so the recommendation it produces is the
recommendation for **no corner in particular**. Stage 2 keeps the lap-level answer — which
is the only actionable answer — but derives it from corner-level evidence, and states the
trade-off explicitly.

Three deliverables:

1. **Corner segmentation** — split a lap into track corners, reproducibly.
2. **Corner behaviour** — per corner, per phase, what the car is doing, with confidence.
3. **Lap tendency resolution** — aggregate corner evidence into one recommendation per
   setup parameter, including which corners it sacrifices.

Non-goals: cross-session knowledge sharing, driver modelling, model training, cloud, LLM.

---

# 2. Why there is no machine learning in Stage 2

Supervised learning needs `(features, known answer)` pairs. The answer we want is *"this
car understeers"* — which is the app's own output. You cannot train on the label you are
trying to produce.

The one genuinely learnable target would be *"driver softened rear ARB → mid-corner
understeer dropped → that cause was correct."* That requires setup-file ingestion. There is
**none** in this project (no `SetupFile`, `readSetup`, or equivalent anywhere in the tree),
and the ATNAS document itself deferred it to "V7 Setup Correlation Layer (optional future)".

Understeer and oversteer are not learned phenomena. They are defined by measurable
relationships between channels this app already reads: steer-vs-yaw gain, front-vs-rear
slip, lateral-G against steering angle. Deterministic formulas with thresholds. A model
would spend hundreds of laps of noisy data rediscovering what `steer_demand − yaw_response`
already states exactly, and would replace a defensible formula with an unexplainable matrix.

The decisive constraint is explainability. Compare:

> `understeer_index = 73/100`

> *62% of your cornering time is in medium and fast right-handers. In those, front slip
> exceeds rear by 4.1% at mid-corner while steering is steady. Consistent across 7 of 9
> laps. Front axle is the limiting one: soften front ARB one click, or reduce front wing.*

The second is a rule. It is also weighted by time-in-corner-class, which is exactly how a
lap-level tendency is produced from corner-level data without tuning per corner. That
weighted aggregation is the real design work in Stage 2, and it is arithmetic.

There is also a toolchain blocker: this is a C++Builder (`bcc64`) application. XGBoost and
similar ship MSVC/MinGW binaries with an incompatible C++ standard-library ABI, so in-app
training is not available at all. If a model is ever needed, the only realistic shape is
**train offline in Python, ship a tiny `.onnx`, infer via the ONNX Runtime C API.** Never
train in-app.

### Where ML is deferred, and narrow

| Task | Stage 2 approach | Needs labels | Verdict |
|---|---|---|---|
| Corner behaviour classification | Physics rules + thresholds | No | **Do this. It is Stage 2.** |
| Lap tendency aggregation | Time-weighted corner average | No | **Do this. It is the "balanced around a lap".** |
| "Something changed" (puncture, damage, mechanical drift) | Isolation Forest or autoencoder | No | Stage 2c. Cheap, ~200 lines, no deps. |
| Driver-style gating (driver error vs setup) | Clustering | No | Nice-to-have, not scheduled. |
| Ranking `CauseEntry` weights | Gradient boosting | **Yes** | Only if a driver-feedback loop is ever built. Offline train, ONNX infer. |

The last row is the only real supervised problem, and it is a product problem before it is
an ML problem: the UI would have to capture whether the driver applied the advice and
whether it helped. `CauseEntry` already carries `weight` / `adjustment` / `direction`
([MotecSetupAnalyzer.h:981](../../MotecSetupAnalyzer.h)), and `diag::rankCauses()`
currently modulates weights by a hand-tuned ±25%
([DiagnosticEngine.h:45-47](../../DiagnosticEngine.h)). That ±25% is precisely what a model
would eventually learn — but not before there is volume and feedback.

### Correction to the "no label" argument

There *is* a usable label available today, and it needs no setup ingestion: **corner exit
speed and time-in-corner versus your own other laps of the same corner.** It does not say
"the car understeers". It says *"T7 is 0.09 s slower than your T7 median, with high front
slip at mid-corner."* That supplies:

- the **weighting** for lap-tendency aggregation (measured, not guessed);
- **post-hoc validation** across sessions, without any setup-file parsing;
- a weak-supervision target later, if one is ever wanted.

It does not change the no-ML conclusion. It removes the claim that no label exists.

---

# 3. Available position data (verified)

Corner segmentation needs a track-position marker. Status per profile, verified against
`MotecDataAnalyser.mapping.json` and the shared-memory headers.

| Profile | Live capture | File import (`.ld`) |
|---|---|---|
| **AMS2** | `mCurrentLapDistance` ([mapping.json:170](../../MotecDataAnalyser.mapping.json)), `Position_X/Y/Z` | `Position_X/Y/Z` ✅ [mapping.json:456-461](../../MotecDataAnalyser.mapping.json), `GPS_Latitude/Longitude` ✅ [:300-302](../../MotecDataAnalyser.mapping.json), `Altitude` ✅ [:20](../../MotecDataAnalyser.mapping.json) |
| **AC EVO** | `Current_Kilometre` (`graphics.current_km`) ✅ [mapping.json:169](../../MotecDataAnalyser.mapping.json), `GPS_Latitude/Longitude` ✅ [:301-303](../../MotecDataAnalyser.mapping.json) | ❌ no `source:"MOTEC"` rows for any position channel |
| **R3E** | `lap_distance`, `lap_distance_fraction` ([r3e.h:583](../../r3e.h)) | n/a (no file import) |
| **PMR** | `lapProgress` ([PmrLiveCapture.h:148](../../PmrLiveCapture.h)) | n/a (no file import) |

Two consequences that matter for sequencing:

1. **AC EVO live is not position-blind.** It exposes a monotonic session odometer already
   mapped as `Current_Kilometre`. Differencing it yields lap-relative distance without any
   dead-reckoning. Only **EVO file import** is position-free.
2. **Build segmentation on the live path first.** All four profiles have position live;
   only AMS2 has it in logged files.

None of these channels currently reach `LapStats`: the `ChannelDispatch` enum in
[analyze_motec_setup.cpp:124](../../analyze_motec_setup.cpp) has no position entries, so the
decoder resolves the alias and discards the value. Wiring them in is a prerequisite (§5).

World XYZ is preferable to lap distance where available: it is geometrically stable across
sessions and files, whereas lap distance drifts with lap-start offset.

---

# 4. Naming: fix this before writing any Stage 2 code

"Corner" currently means **wheel position** in this codebase, and Stage 2 needs it to mean
**track corner**. The collision is already live in the `AnalysisAlias` enum, where
`WheelSlipLF/RF/LR/RR` are commented "per-corner wheel slip"
([MotecSetupAnalyzer.h:326](../../MotecSetupAnalyzer.h)).

Rename the wheel sense first, in one pass, before `TrackCornerStats` exists:

| Current | New |
|---|---|
| `DamperCornerStats` | `DamperWheelStats` |
| `detail::evaluateDamperCorner(stats, …)` | `detail::evaluateDamperWheel(…)` |
| `LapStats::damperLF/RF/LR/RR` | unchanged (already wheel-suffixed) |
| comment "per-corner wheel slip" | "per-wheel slip" |
| `DamperMetrics` corner wording | wheel-station wording |

`LapStats::cornerEntry` / `cornerExit` are *phase* accumulators, not wheels and not track
corners; leave the names but re-comment them as "entry phase" / "exit phase".

Skipping this step guarantees a class of bug where a wheel index is read as a corner index.

---

# 5. Data model

## 5.1 Principle: instantiate existing accumulators per corner

`LapStats` is **not** aggregate-only. It already holds mergeable, non-trivial accumulators:
`VelocityHistogram`, `DamperWheelStats` (with `merge()`), `PhaseAccumulator phases[7]`,
`LapDelta`, and raw sums for steer/yaw covariance
([MotecSetupAnalyzer.h:1653-1710](../../MotecSetupAnalyzer.h)).

The gap is not "only mean/min/max". The gap is that accumulators are **lap-scoped instead of
corner-scoped**. Stage 2 therefore does not require per-sample retention. It requires:

1. a corner boundary signal during the sample loop;
2. a vector of corner-scoped accumulators;
3. `merge()` at lap boundaries to pool the same corner across laps.

All three primitives already exist.

## 5.2 Corner identity

`CornerKey` must be stable enough that "T7" in next week's file is the same T7. Three tiers,
attempted in order, degrading explicitly:

**Tier 1 — geometric (AMS2 live + file, EVO live).** Accumulate the lap as an XYZ polyline
(or lat/lon projected to local tangent plane). Segment the lap into corners by **peak
detection on smoothed `|latG|`** — see §5.2.1 for why threshold crossing does not work. Sort
corners by arc length from the start line to assign T1…Tn. Key =
`(trackId, layoutId)`, matched lap-to-lap by nearest **apex arc position** within
`cornerMatchToleranceM` (§5.3.3). Stable across sessions and files.

## 5.2.1 Segmentation primitive: peaks, not threshold crossings

The first implementation detected corners as contiguous runs where
`|latG| > cornerLatGMin`. On a real 22-lap Road America session (Ginetta G55 GT4, AMS2) this
produced between **7 and 14 corners per lap on a 14-corner track**, varying from lap to lap.
The reason is structural: between adjacent corners at Road America the `|latG|` trace sits
within hundredths of a g of any plausible threshold, so whether a given corner "starts"
depends on where the trace happens to sit. Lowering the release threshold made it worse —
runs lasted 20–34 s, i.e. whole sectors merged — so **the dominant failure mode is merging,
not splitting**, and no threshold fixes it.

Peak detection makes the corner count equal the number of `|latG|` peaks, which is
independent of where the trace sits between corners. `CornerSegmenter::detectRuns()` does:

1. **Smooth** `|latG|` with a centred moving average over `cornerSmoothSec` (NaN-aware;
   window in samples derived from the measured mean sample spacing).
2. Find **local maxima** by slope-sign change; a plateau yields one peak at its centroid.
3. Discard peaks below `cornerLatGMin`.
4. Iteratively **merge adjacent peaks** that are closer than `cornerMergeGapSec` *or* whose
   separating saddle is less than `cornerPeakProminenceMin` below the smaller of the two
   peaks; the smaller peak is erased.
5. Emit one run per surviving peak. Run **edges are the saddles** shared with each
   neighbour, walked inward until the smoothed trace rises back to `cornerLatGReleaseMin`.

Acceptance (`cornerMinDurationSec`, `cornerMinSamples`) is applied to the resulting runs
unchanged. Measured operating point on the file above: `smooth=1.50 s`,
`prominence=0.45 g`, `latGMin=0.35 g`, `release=0.20 g`, `mergeGap=0.80 s` → **14
well-supported corners**, exactly the track's corner count, holding 93.8 % of lap time.

Two consequences that tests and future tuning must respect:

- **`cornerSmoothSec` is a time window, so it is speed-dependent.** It is tuned for a
  high-speed road course. A tight street circuit with 1 s corners will need a smaller value;
  a per-lap or per-track adaptation is future work, not v1.
- **Peak detection needs a descent after the last corner.** A stream that ends on a load
  plateau yields no final peak. Real laps always end on a straight; synthetic test streams
  must too.

**Tier 2 — event sequence (EVO file, and any profile lacking position).** Same latG/steer
onset detection, keyed by `(trackId, sequenceIndex)` plus a distance-ratio fingerprint
(corner length / lap length, gap to next corner / lap length). Works, but breaks when a
driver takes an alternate line, skips a chicane, or posts a partial lap. Re-align by
matching the fingerprint, and **downgrade confidence** when alignment is inferred rather
than measured.

**Tier 3 — anonymous character buckets (fallback).** Do not name corners. Bucket by
character: `LowLeft`, `LowRight`, `MediumLeft`, `MediumRight`, `HighLeft`, `HighRight`,
derived from mean `|latG|` and corner duration. Loses "T7 hurts" transparency but still
delivers the balanced recommendation, which is the actual goal. Ship this if Tier 1/2 slip.

Tier 3 alone is a shippable Stage 2.

## 5.3 Structures

New header `CornerAnalysis.h`. Reuses `StatSummary`, `PhaseAccumulator`, `VelocityHistogram`,
`DamperWheelStats` unchanged.

```cpp
enum class CornerTier : unsigned char { Geometric = 0, EventSequence = 1, CharacterBucket = 2 };

enum class CornerClass : unsigned char {        // Tier 3 buckets; also used for aggregation
    Unknown = 0, LowLeft, LowRight, MediumLeft, MediumRight, HighLeft, HighRight
};

struct CornerKey {
    std::string trackId;
    std::string layoutId;
    int         sequenceIndex = -1;   // 1-based T1..Tn; -1 for CharacterBucket
    CornerClass cls = CornerClass::Unknown;
    CornerTier  tier  = CornerTier::EventSequence;
    bool isValid() const;             // usable as an identity at all
    bool sameIdentityAs(const CornerKey&) const;  // coarse, used by Tier 3
    bool operator<(const CornerKey&) const;       // coarse ordering
};

/// One track corner, one lap. Accumulators are corner-scoped copies of the
/// lap-scoped ones already in LapStats — same types, same merge() semantics.
struct CornerStats {
    CornerKey key;
    double startTimeSec = 0.0, endTimeSec = 0.0;
    double durationSec  = 0.0;          // time-in-corner: the aggregation weight
    double arcLengthM   = std::numeric_limits<double>::quiet_NaN();
    double apexArcM     = std::numeric_limits<double>::quiet_NaN();  // lap arc position of the
        // centroid apex; the Tier 1 lap-to-lap matching coordinate (§5.3.3). NaN when the
        // profile has no usable position channel.
    double minSpeedKmh  = std::numeric_limits<double>::quiet_NaN();
    StatSummary exitSpeed;            // pooled across laps — see §5.3.2
    StatSummary apexLatG;             // signed; magnitude is the class input, sign is direction
    // Left/right comes from the SIGN of steerAngle, matching PhaseAccumulator::add()
    // (steer > 0 = left). Do NOT introduce a second convention here. isLeftHander is
    // derived from the dominant sign, not stored independently.
    bool   isLeftHander = true;

    // Phase-scoped evidence, same 7 phases as LapStats::phases[].
    PhaseAccumulator phases[kDrivingPhaseCount];

    // Per-wheel evidence inside this corner only.
    DamperWheelStats damperLF, damperRF, damperLR, damperRR;
    StatSummary      wheelSlipLF, wheelSlipRF, wheelSlipLR, wheelSlipRR;
    StatSummary      brakeTorqueLF, brakeTorqueRF, brakeTorqueLR, brakeTorqueRR;
    StatSummary      susTravelLF, susTravelRF, susTravelLR, susTravelRR;
    StatSummary      bumpStopLF, bumpStopRF, bumpStopLR, bumpStopRR;

    std::size_t sampleCount = 0;
    void merge(const CornerStats& other);   // pool the same corner across laps
};

/// Corner pooled across all valid laps, plus the trust metadata §6 requires.
struct CornerEvidence {
    CornerKey key;
    CornerStats pooled;
    int   lapsObserved = 0;      // how many valid laps contained this corner
    int   totalValidLaps = 0;
    double confidence = 0.0;     // §6
    double timeShare  = 0.0;     // pooled.durationSec / sum of all corners' durationSec
    CornerClass cls = CornerClass::Unknown;
    std::vector<std::string> caveats;   // e.g. "identity inferred (Tier 2)"
};
```

`LapStats` gains:

```cpp
    std::vector<CornerStats> corners;      // track corners, this lap only
    CornerTier cornerTierUsed = CornerTier::EventSequence;
    bool cornersAvailable() const { return !corners.empty(); }
```

and `averageSelectedLaps()` gains a sibling that pools by `CornerKey` across the selected
laps rather than merging everything into one bucket.

## 5.3.1 `trackId` / `layoutId` do not exist yet — blocking prerequisite

`CornerKey` is keyed on `trackId` and `layoutId`, but **neither exists anywhere in the
codebase.** The only track identity available is free-text `LapStats::trackName`
([MotecSetupAnalyzer.h:1563](../../MotecSetupAnalyzer.h)), sourced from the LD header string at
offset 350 ([MotecToCSV.h:29](../../MotecToCSV.h)) or per-profile live strings. Real observed
values include `"Silverstone_GP"` and `"Unknown circuit"`. There is **no layout field at all**
— `Silverstone GP` vs `Silverstone National` vs `Silverstone Indy` would share a name.

Left as-is, Tier 1 identity silently breaks between files: the same physical corner gets two
keys, pooling splits, `lapsObserved` halves, and confidence collapses without any error. This
fails quietly, which is the worst way for it to fail.

Required before Tier 1 can ship:

1. **Normalise** `trackName` → `trackId`: trim, collapse whitespace/underscores, casefold, strip
   parenthesised suffixes. Deterministic, no data file, catches the common `"Silverstone GP"` vs
   `"Silverstone_GP"` case.
2. **Derive `layoutId`** — do not trust the name for this. Use a **geometric fingerprint**:
   rounded lap arc length (metres) plus start/finish heading. Two layouts of one circuit differ
   in length, so this distinguishes them without a track database. Persist it in the key.

   **The fingerprint must be latched once per session, not computed per lap.** Both the lap arc
   length and the start/finish heading come from wherever the first "moving" sample of a lap
   happens to land, so they vary within a single session for reasons unrelated to the track:
   measured arc length ranged **6445–6481 m** and the start-heading spread was **28.31°** on one
   Road America session. No heading bucket can both absorb a 28° spread and discriminate two
   real layouts, so per-lap fingerprinting is impossible. `finalizeCorners()` therefore computes
   the fingerprint from the **first lap whose arc length is plausible** (`isLayoutLengthPlausible()`,
   ≥ 500 m — this stops a 47.9 m out-lap from stamping the whole session) and reuses it for every
   lap. Buckets are coarse: **250 m** of length and **45°** of heading. A session that straddles
   a bucket boundary gets a different `layoutId` and simply fails to pool with a previous
   session — a safe, visible failure rather than a silent wrong merge.
3. **Never key on `"Unknown circuit"`** — treat missing track identity as Tier 3 only, with a
   caveat. A key built from a placeholder string pools unrelated sessions together.

A curated track registry is the eventual answer but is not required for v1; the geometric
fingerprint is sufficient and needs no maintenance.

## 5.3.2 `CornerStats::merge()` semantics

`merge()` pools one corner across laps. The member types are not uniformly mergeable, and
getting this wrong produces silently wrong stddevs — so the rule is explicit per type:

| Member | Merge rule | Note |
|---|---|---|
| `StatSummary` | `sum += `, `count += `, `min`/`max` via `std::min`/`std::max` guarded on `other.count > 0` | Matches `PhaseAccumulator::merge()` exactly. **`StatSummary` has no stddev** ([MotecSetupAnalyzer.h:1127](../../MotecSetupAnalyzer.h)) — it is sum/min/max/count only. Do not call a `stddev()` that does not exist; if a spread metric is needed, add `sumSq` to `StatSummary` as its own change and update `PhaseAccumulator::merge()` in the same commit. |
| `VelocityHistogram`, `DamperWheelStats` | delegate to existing `merge()` | Both already merge correctly, including `sumSq`, so stddev survives. `DamperWheelStats::merge()` merges only `histogram` and discards `lastTravel`/`lastTime` — correct, those are per-stream state. |
| `PhaseAccumulator` | delegate to existing `merge()` | Handles the L/R sample counters and `layoutBiasRatio()` inputs. |
| `startTimeSec`, `endTimeSec` | **do not merge** — keep the first lap's values | These are per-lap wall positions; averaging them is meaningless. Set from the representative lap only. |
| `durationSec`, `arcLengthM` | accumulate (`+=`) | Pooled totals; `timeShare` is computed after pooling from these. |
| `minSpeedKmh` | `std::min` | |
| `exitSpeedKmh`, `apexLatG` | accumulate into `StatSummary`, not a scalar | A single pooled scalar loses the lap-to-lap spread that §6 confidence needs. Prefer `StatSummary exitSpeed;` / `StatSummary apexLatG;` over the doubles in the sketch above. |
| `isLeftHander` | must be **equal** across merged corners | A disagreement means the keys matched but the corners differ — record a caveat and cap confidence, do not silently pick one. |
| `sampleCount` | `+=` | |

Guard: `merge()` must be a no-op when `other.key != key`. Assert it in the pooling test.

## 5.3.3 Lap-to-lap matching: apex **arc position**, not apex coordinates

The sketch above keyed Tier 1 corners on rounded apex `X`/`Z`. That does not pool. Measured
on the Road America file, the same corner's apex coordinates differ by tens of metres
lap-to-lap, so exact `int` equality never matched and a 22-lap / 14-corner file produced
**221 distinct pooled entries**, every one `laps=1/22`. Three separate causes:

1. whole-metre apex coordinates with exact equality — the quantisation is finer than the noise;
2. a `layoutId` length bucket of 10 m — tighter than the lap-length noise (arc 6445–6481 m
   within one session, see §5.3.1);
3. `cls` inside `CornerKey` — one corner straddling a class boundary splits into two entries.

The fix is to stop treating the key as the identity for Tier 1 and match **geometrically**
instead. `poolCorners()` finds the nearest already-pooled corner by `apexArcM` and merges if
it is within `cornerMatchToleranceM`; otherwise it starts a new entry.

Why arc position and not X/Z: along-lap arc position is monotonic, so lap-to-lap noise
appears as a small *along-track offset* rather than 2-D scatter, and matching becomes a 1-D
nearest search. Measured drift with the final apex definition: **2 m average, 8 m worst**
against a `cornerMatchToleranceM = 80 m`. Headroom is comfortable — the smallest gap between
*adjacent* corners on the lap is **226 m**, so a 80 m tolerance cannot chain two real corners.

**Apex selection is a centroid, not the single max-`|latG|` sample.** On long corners the
load plateau makes the arg-max essentially random along the corner: up to **68 m** of drift
on T8. The apex is therefore the mean arc position of every sample at ≥ 90 % of the peak
`|latG|` (two-pass over the run). `apexLatG` still reports the *signed* peak, because the
mean would shrink toward zero for a corner that straddles a direction change.

Two consequences for callers:

- **Tier 1 keys of one layout are deliberately equivalent** (`trackId`, `layoutId` only).
  Anything that sorts or maps corners must break the tie itself — `buildCornerEvidence()`
  sorts by `apexArcM`. `std::map<CornerKey, …>` can no longer express corner identity;
  pooling is `poolCorners()`, and it returns `bool` because mixing Tier 1 and Tier 3 keys in
  one accumulator would emit two entries per corner (on a tier mismatch it returns `false`
  and `averageSelectedLaps()` clears `corners`).
- **`cls` and `sequenceIndex` are excluded from Tier 1 identity.** They are reported, not
  keyed.

## 5.3.4 One-lap artifacts must be filtered before time shares

Segmentation leaves a few one-lap detections per session (a kerb strike, a snap, a partial
lap). `CornerEvidenceOptions::minLapsForTable` drops corners observed in fewer than N valid
laps — **and it must filter before `timeShare` is computed**, otherwise a one-lap artifact
takes a slice of the lap away from the corners that reproduce, and time share is exactly the
weight §7/Stage 2b will use to balance the car. Backed by `cornerMinLapsForTable` (default 3)
and the `[CornerSegmentation] MinLapsForTable` INI key. On the reference file: 17 pooled
entries → 15 in the table, and the 12 corners that reproduce in at least half the laps hold
**93.8 % of lap time**.

## 5.4 Wiring

1. Add `CH_POSITION_X/Y/Z`, `CH_GPS_LAT`, `CH_GPS_LON`, `CH_LAP_DISTANCE`,
   `CH_ODOMETER_KM` to `ChannelDispatch` and the dispatch map in
   [analyze_motec_setup.cpp](../../analyze_motec_setup.cpp).
2. Feed them to a `CornerSegmenter` alongside the existing `addHandlingSample()` call, so
   phase classification and corner segmentation share one sample stream.
3. Live path: same segmenter, driven by the resolved channel table in
   [LiveChannelResolver.h](../../LiveChannelResolver.h). Add the position aliases to the
   per-profile mapping rows.
4. `SessionRecorder` stays as-is. Stage 2 does not need raw retention.

**Measured caveat: do not rely on a lap-distance channel.** AMS2 exposes `CURRENT_LAP_DISTANCE`
in the dispatch map but `lapDistanceMaxM` comes out **NaN for every AMS2 lap** — the sim does not
deliver a usable value. All lap geometry in 2a therefore comes from integrating the XYZ polyline
(`LapGeometry`), which is the path that must work regardless. The distance channels are still
wired because R3E (`lap_distance_fraction`) and PMR (`lapProgress`) do provide them.

---

# 6. Confidence and data quality

Every corner-level and tendency-level assertion carries trust. Adopt the ATNAS discipline,
drop the infrastructure: **`{value, confidence, sampleCount, lapsObserved, lastUpdated}`**
on every emitted finding. No database, no knowledge packages — these are fields on the
in-memory structs and lines in the report.

Reuse the existing scorer rather than inventing one:
`computeDiagnosticConfidence(thresholdProximity, sampleCount, lapsReproduced, channelCoverage)`
([MotecSetupAnalyzer.h:1069](../../MotecSetupAnalyzer.h)) already combines proximity, sample
volume, cross-lap reproduction and channel coverage. For corners, `lapsReproduced` becomes
`CornerEvidence::lapsObserved` and channel coverage is computed over the corner-scoped
channels.

**Implemented in 2a as a deliberate simplification.** `buildCornerEvidence()` does *not* call
that scorer, because two of its four inputs do not exist for a corner: `thresholdProximity`
presupposes a threshold the corner was checked against (Stage 2b supplies that), and
`channelCoverage` is a lap-level notion. v1 uses two saturating factors instead:

```
conf = min(1, lapsObserved / totalValidLaps) * min(1, lapsObserved / minLapsReproduced)
```

capped at `cornerTier2ConfidenceCap` for any non-Geometric identity tier and/or a
`directionConflict`. Revisit when §7 metrics exist and there is a real threshold to be near.

Hard gates, all in `g_thresholds` (§11):

- A corner emits no symptom below `cornerMinSamples`.
- A corner appearing in fewer than `cornerMinLapsReproduced` valid laps is reported as
  *observed once*, never as a tendency.
- Tier 2 identity caps confidence at `cornerTier2ConfidenceCap`.
- Existing rule: `AsymmetryVerdict::LikelyLayoutPhaseArtifact`
  ([MotecSetupAnalyzer.h:1536](../../MotecSetupAnalyzer.h)) still applies per corner — a
  left-only track must not be read as a mechanical asymmetry.

"Garbage in, garbage out" is retained as a principle. `DataQualityEngine` as a separate
subsystem is not: the quality checks are the gates above, evaluated inline.

---

# 7. Corner behaviour classification

Deterministic, per corner, per phase. These are the formulas the ATNAS math spec gestured at,
made explicit and tied to channels this app already has.

## 7.1 The reference problem, restated once

**Every metric below needs a reference, and the app does not have a per-car theoretical one.**
What yaw gain *should* this car produce at 110 km/h with 3° of steer? Unknown. Therefore the
reference is always **the driver's own distribution**, never a population and never a global
0–100 normalisation. The ATNAS formula `normalised = (x − min)/(max − min)` is self-referential
and is **not** used.

This is load-bearing: the deterministic path is only defensible because the comparison is
against the driver's own distribution, not an absolute scale.

## 7.2 Baseline definition (shared by all metrics)

A metric is compared against a baseline, not a constant. Define once, reuse everywhere:

- **Baseline unit**: `(carId, trackId, layoutId, CornerClass, phase)` — e.g. all `MediumRight`
  corners' `MidCorner` phase, this car, this track.
- **Statistic**: median of the per-corner metric value across the distinct corners in that
  class, pooled over valid laps. Median, not mean, so one anomalous corner does not shift the
  reference for the others.
- **Spread**: median absolute deviation (MAD), converted to a sigma-equivalent with the
  standard `1.4826 · MAD` factor. MAD not stddev because the sample is a handful of corners.
- **Minimum support**: `baselineMinCorners` distinct corners **and** `baselineMinLaps` valid
  laps. Below either, the metric emits **no verdict** — it does not fall back to a global
  constant. Silence is correct here.
- **Persistence**: v1 computes the baseline within the loaded session only. Cross-session
  persistence is Stage 2c (§10); do not fake it by reusing thresholds across cars.

A metric flags when `|value − median| > flagSigma · sigmaEquivalent`, with `flagSigma` from
§11. Direction of the flag (understeer vs oversteer) comes from the sign of the deviation.

## 7.3 Metrics

`ε` in every ratio below is `steerMinCornering` from `g_thresholds` — reuse the existing
threshold, do not add a new one. All ratios are computed on phase averages, not per sample.

| Metric | Definition | Flags when | Channels |
|---|---|---|---|
| Rotation entry | `yawRate / max(\|steer\|, ε)` in `CornerEntryRelease` | deviation > `flagSigma` | `ROTY`, `STEER_ANGLE` |
| Rotation mid | same ratio in `MidCorner`; also record `steerStability` = steer spread | deviation > `flagSigma`, and `steerStability` above `steerUnstableMax` marks the sample unreliable | `ROTY`, `STEER_ANGLE` |
| Rotation exit | `yawRate` rising while `steer` falling in `ExitReThrottle` | sign of the two trends disagrees with baseline more than `flagSigma` | `ROTY`, `STEER_ANGLE` |
| Understeer index | measured yaw gain below baseline at matched speed and steer | positive deviation > `flagSigma` | `ROTY`, `STEER_ANGLE`, `SPEED` |
| Oversteer index | yaw excess plus counter-steer rate in exit | positive deviation > `flagSigma` | `ROTY`, `STEER_ANGLE`, `THROTTLE` |
| Traction exit | peak rear slip in `ExitReThrottle`, TCS activation share | above baseline by > `flagSigma` | `WHEEL_SR_LR/RR`, `TCS_ACTIVE` |
| Braking stability | steering correction rate in `BrakingApproach`, plus ABS share | above baseline by > `flagSigma` | `STEER_ANGLE`, `ABS_ACTIVE` |
| Front/rear slip split | `frontSlip − rearSlip` at mid-corner | deviation > `flagSigma` | `WHEEL_SR_*` |

**Matching speed and steer** for the understeer index means bucketing samples (e.g. 10 km/h
speed bands crossed with steer bands) before comparing, otherwise a slow corner is compared
against a fast one and the "reference" is meaningless. This is the most error-prone metric in
the set; implement it last and test it against hand-built data.

Output per corner per phase is a set of existing `DiagnosticFinding` objects
([MotecSetupAnalyzer.h:1018](../../MotecSetupAnalyzer.h)) — `symptomId`, `severity`,
`confidence`, `evidence[]`, `rankedCauses[]`, `confounders[]`, `phaseWindow` — with one new
field, `CornerKey corner`, so findings can be attributed to a corner.

This un-stubs code that is already waiting for it:
`BrakeLockupInstabilityRule` notes "per-corner wheel speeds are NOT exposed via DataProvider"
and falls back to an axle proxy ([DiagnosticEngine.h:364](../../DiagnosticEngine.h)), and
`ThermalDegradationRule` is registered but always returns empty
([DiagnosticEngine.h:725](../../DiagnosticEngine.h)). Both become real once corner-scoped
channels exist.

---

# 8. Lap tendency: the resolver

This is the deliverable. Everything before it is plumbing.

## 8.1 The parameter interaction table

> **This section was rewritten after checking the real catalog.** The original design —
> invert `RuleConfig`'s symptom→cause table to get parameter→symptom — **does not work.**
> Evidence below. Do not implement the inversion.

### Why inversion fails

`RuleConfig` maps **symptom → causes**, each `CauseEntry` carrying `adjustment`
(`reduce_rear_rebound`) and `direction` (`softer`/`stiffer`/`reduce`/`increase`). Inverting it
assumes the catalog records both directions of every parameter. It does not. It is a
**symptom→fix** table: it only ever records the direction that *helps*, because nothing in the
app has ever needed to ask what a fix breaks.

Measured against the actual `buildDefaults()` catalog (10 symptoms, 40 causes, 31 distinct
`adjustment` strings):

| Finding | Consequence |
|---|---|
| Of 20 declared parameters, only ~8 appear at all. Absent: `front/rear_toe`, `rear_camber`, all four axle-scoped damper LSR/HSR, `rear_wing`, `rake`, `diff_accel` | Resolver is structurally silent on half the setup sheet |
| `front_ARB`, `rear_ARB`, `front_spring`, `front_camber`, `brake_bias`, `front_wing` each appear in **one direction only** | `cost(P, opposite(dir))` evaluates to **0**, so `net == benefit` |

With cost identically zero, the resolver degenerates into *"always recommend whichever
direction the catalog happens to mention"* — it would advise softening both ARBs on a car that
understeers. That is the exact failure mode this feature exists to prevent, so shipping the
inversion is worse than shipping nothing.

### Design: an explicit `parameterInteractions` table

The resolver gets its **own** table, the single source of truth for both directions. The
existing catalog stays untouched and keeps driving today's per-symptom advice.

```jsonc
"parameterInteractions": [
  { "param": "front_ARB", "dir": "softer",
    "edges": [ {"symptom": "front_understeer_entry", "effect": "worsens", "weight": 0.30},
               {"symptom": "front_understeer_exit",  "effect": "worsens", "weight": 0.25},
               {"symptom": "rear_oversteer_entry",   "effect": "improves", "weight": 0.30} ] }
]
```

- `benefit(P,dir)` = sum of `weight` over `effect == "improves"` edges
- `cost(P,dir)` = sum of `weight` over `effect == "worsens"` edges
- Every parameter must have **both** directions present with non-empty edges, or it is
  excluded from the resolver and listed in the report's "not evaluated" section. Enforce this
  at load time — a missing direction is the bug that broke the inversion design.
- Overridable from `rules.json`, same precedence as everything else here.
- Scope: ~40 rows covering the parameter list below. This is vehicle-dynamics authoring, not
  code; it is the main remaining content work in Stage 2b.

Parameters in scope: `front_ARB`, `rear_ARB`, `front_spring`, `rear_spring`, `brake_bias`,
`front_ride_height`, `rear_ride_height`, `front_damper_lsr`, `front_damper_hsr`,
`rear_damper_lsr`, `rear_damper_hsr`, `front_camber`, `rear_camber`, `front_toe`, `rear_toe`,
`front_wing`, `rear_wing`, `ride_height_split (rake)`, `diff_preload`, `diff_accel`.

### Resolved: ARB polarity in the catalog was inverted (fixed)

The catalog used to say the opposite of standard vehicle dynamics, and the resolver would have
inherited whichever reading was wrong:

| Catalog entry | Was | Now |
|---|---|---|
| `front_understeer_entry` | `front_roll_stiffness_low` → `stiffen_front_anti_roll` [stiffer] | `front_roll_stiffness_high` → `soften_front_anti_roll` [softer] |
| `front_understeer_exit` | `front_roll_stiffness_low` → `stiffen_front_anti_roll` [stiffer] | `front_roll_stiffness_high` → `soften_front_anti_roll` [softer] |
| `rear_oversteer_entry` | `rear_roll_stiffness_low` → `stiffen_rear_anti_roll` [stiffer] | `rear_roll_stiffness_high` → `soften_rear_anti_roll` [softer] |

Weights were preserved; only the cause id, adjustment and direction changed. The three
`[SymptomWeights]` keys in the checked-in `MotecDataAnalyser.thresholds.ini` were renamed to
match, otherwise the operator's stored weights would have silently stopped applying.

Why this needed a human: the catalog is internally self-consistent, so **the cost model cannot
catch a wrong sign** — benefit and cost would carry the same inverted sign and the arithmetic
stays clean while the advice is backwards. `docs/TUNING_RECOMMENDATIONS.md` already had the
correct polarity, which is what made the code the odd one out.

Pinned by `testAntiRollBarPolarity()` in `scripts/test_comparison_engine.cpp`, which asserts the
corrected cause/adjustment/direction **and** that the inverted adjustment is absent.

**Open observation to validate with Stage 2 data, not to encode now.** The driver reports the
catalog's (inverted) ARB advice appeared to work *mostly in slow corners*. Two readings are
consistent with that, and they are not distinguishable from the current data:

- ARB effects scale with lateral load transfer, so they are genuinely weaker in slow corners —
  a change made there may have been within noise, and the perceived effect came from whatever
  else changed alongside it.
- Slow corners are traction-limited rather than grip-limited, where ARB changes shift peak
  grip distribution on exit in ways the mid-corner load-transfer argument does not describe.

Do **not** add a corner-class condition to the ARB edges on the strength of this. Once §7
produces per-corner findings, compare the same symptom's severity in Low vs High corner classes
against what was actually adjusted, and let the data decide whether
`parameterInteractions` needs per-corner-class weights. Until then the edges stay
corner-class-agnostic and §8.2's `timeShare` weighting is the only corner-level modulation.

## 8.2 Scoring

For each candidate action `(P, dir)`:

```
benefit(P,dir) = Σ_corners  Σ_symptoms  w(c) · conf(c,s) · improveWeight(s, P, dir)
cost(P,dir)    = Σ_corners  Σ_symptoms  w(c) · conf(c,s) · worsenWeight(s,  P, dir)
net(P,dir)     = benefit − cost
```

where:

- `w(c)` = `CornerEvidence::timeShare` — fraction of cornering time spent in that corner.
  Time-in-corner is the correct first-order proxy for lap-time sensitivity: a setup change
  in a 6-second corner matters more than in a 1.5-second one.
- `conf(c,s)` = the finding's confidence for symptom `s` in corner `c`.
- `improveWeight` / `worsenWeight` come from `parameterInteractions` (§8.1), **not** from the
  symptom catalog.
- A symptom absent from a corner contributes 0 to both sides.

### The score is dimensionless — calibrate the gate, do not guess it

`net` is a sum of `timeShare × confidence × weight`. It has **no units**, and its magnitude
scales with how many symptoms fire and how many edges a parameter has. A threshold like
`net > 0.05` is meaningless until the scale is pinned. Two consequences:

1. Normalise before gating: divide `benefit` and `cost` by the total weight of *all* edges
   touching `P` in both directions, so parameters with long edge lists do not dominate short
   ones. Then `net ∈ [-1, +1]`.
2. Set `netRecommendationMin` and `benefitCostRatioMin` from the worked example below plus
   real data, not from intuition. Re-check after any edit to `parameterInteractions`, since
   edge counts change the scale.

### Worked example (two corners) — the acceptance fixture

Track with two corners. `parameterInteractions` for `rear_ARB`:

| dir | improves | worsens |
|---|---|---|
| `softer` | `rear_oversteer_entry` 0.30 | `front_understeer_exit` 0.25 |
| `stiffer` | `front_understeer_exit` 0.30 | `rear_oversteer_entry` 0.25 |

Observed findings:

| Corner | timeShare | symptom | conf |
|---|---|---|---|
| T4 (high-speed L) | 0.60 | `rear_oversteer_entry` | 0.80 |
| T11 (medium R) | 0.40 | `rear_oversteer_entry` | 0.70 |

No corner reports `front_understeer_exit`, so it contributes 0 to both sides.

```
benefit(rear_ARB, softer) = 0.60·0.80·0.30 + 0.40·0.70·0.30 = 0.144 + 0.084 = 0.228
cost   (rear_ARB, softer) = 0                              (symptom absent)
net    (rear_ARB, softer) = 0.228

benefit(rear_ARB, stiffer) = 0                              (symptom absent)
cost   (rear_ARB, stiffer) = 0.60·0.80·0.25 + 0.40·0.70·0.25 = 0.120 + 0.070 = 0.190
net    (rear_ARB, stiffer) = −0.190
```

`softer` wins on `net`, and `cost == 0` here — which is **legitimate in this fixture** because
the worsened symptom genuinely was not observed. It is not the degenerate case: the table has
a cost edge, the corner data just did not trigger it. The regression test asserting
`net(softer) == 0.228` and `net(stiffer) == −0.190` to `1e-9` is the arithmetic acceptance
check for §8.2.

Note what the fixture does **not** prove: that a zero-cost result is normal. Add a companion
fixture where `front_understeer_exit` *is* present in a high-time-share corner and `softer`
loses. Both are required, or the test suite cannot tell a working cost model from a missing one.

Refinements deliberately deferred, noted so they are not mistaken for omissions:

- **v2 weighting**: replace `timeShare` with measured corner-time deficit versus the
  driver's own median for that corner (§2 label). Better proxy for lap-time impact.
- **v2 cost**: cost currently only counts symptoms already present. Pushing a *healthy*
  corner toward its threshold is a real cost that v1 does not see. Mitigation in v1: report
  the nearest healthy corner's margin alongside the recommendation.

## 8.3 Decision rules

- Emit a recommendation only when `net(P,dir) > netRecommendationMin` **and**
  `benefit / max(cost, ε) > benefitCostRatioMin`.
- Rank by `net`, emit at most `maxRecommendationsPerParam` (default 1) per parameter, and
  cap the report at the top 3 parameters overall.
- **Say nothing when there is nothing good to say.** If no action clears both gates, the
  output is: car is balanced within the resolution of this data, or the deficit is
  driver- or track-limited. This outcome must be reachable and must not be padded.
- Never emit two actions on the same parameter in the same report.
- Actions that are net-positive but whose cost concentrates in a single high-time-share
  corner are flagged `Contested` rather than `Recommended`.

## 8.4 Output contract

Adopt the ATNAS RaceEngineer shape — the one genuinely good part of that document — as the
report line format. Localised EN/FR via the existing `tr()` pattern.

> **No lap-time prediction in v1.** An earlier draft printed `Net gain: +0.14 s/lap
> (estimated, ±0.06 s)`. Nothing in the app can derive seconds from `net`, and a fabricated
> precision figure on a setup recommendation is worse than none. v1 reports the
> **dimensionless score** and the **time-share of affected corners** — both actually computed.
> Seconds become reportable in Stage 2c, when measured corner-time deficits exist (§8.2 v2),
> and only as a measured delta, never as a model estimate.

```
Parameter:  rear anti-roll bar
Action:     soften 1 click
Score:      net +0.23  (benefit 0.23 / cost 0.00)   [dimensionless — see §8.2]
Fixes:      entry oversteer — T4 (60% of cornering time), T11 (40%)   [7 laps, HIGH confidence]
Worsens:    nothing observed in these laps
Evidence:   rear slip exceeds front by 4.1% at mid-corner in T4/T11,
            steady steering, consistent across 7 of 9 valid laps.
Caveat:     no counter-symptom was observed this session; that is not a guarantee
            of no downside. Nearest healthy corner T2 has only 1.2 °C of margin.
Confidence: 78%
```

The `Worsens:` line must always be printed, never omitted — a reader has to be able to tell
"no cost observed" from "cost not modelled". A parameter missing a `parameterInteractions`
entry in one direction is excluded entirely and listed under a separate **Not evaluated**
heading, so it can never surface as a zero-cost free win.

Routed to a new `ReportSection::CornerBalance`
([LapReportGenerator.h:17](../../LapReportGenerator.h)), with the per-corner detail table in
`ReportSection::Diagnostics`. The existing `Suspension` and `Handling` sections keep their
current lap-average behaviour unchanged — Stage 2 adds, it does not replace.

Downstream surfaces that must be updated in the same change, or they silently drop the section:
the `ReportSection` → tab mapping and paint path in
[MotecSetupForm.cpp](../../MotecSetupForm.cpp) (`UpdateReportTabs`), the EN/FR `tr()` string
table, `ReportJsonWriter`'s section list ([ReportJsonWriter.h:225](../../ReportJsonWriter.h))
— whose payload enumerates exactly eight sections and would omit `CornerBalance` — and
[TabletReportPage.h](../../TabletReportPage.h). Add `CornerBalance` to the expected-section
check in [scripts/validate_report_json.py](../../scripts/validate_report_json.py), otherwise
the validator passes while the section is missing everywhere downstream.

---

# 9. What was dropped from the ATNAS package

| ATNAS element | Decision |
|---|---|
| Qt6 stack migration | **Dropped.** App stays C++Builder/VCL + GDI+. |
| SQLite as system of record | **Dropped.** No new persistence in Stage 2. |
| `DataQualityEngine` subsystem | **Reduced** to inline gates in §6. |
| Vehicle Behaviour Vector | **Reduced** to the §7 metrics; no 13-dimension normalised vector. |
| Vehicle Fingerprint, KnowledgeDatabase | **Deferred.** §10 calibration covers the need. |
| Observed Physics Engine | **Renamed** — the "observed vs measured" honesty is kept, the subsystem is not. |
| Prediction Engine, XGBoost, neural net | **Dropped.** §2. |
| In-app training ("Thread 5") | **Dropped.** ABI-incompatible with `bcc64`. |
| `.atnaspkg` knowledge sharing, merge rules | **Dropped.** |
| `Drivers` entity | **Deferred.** |
| 6-thread model | **Dropped.** No new threading; segmentation runs inline in the existing sample loop. |
| Anomaly Engine | **Deferred** to Stage 2c, narrow (§2 table). |
| RaceEngineer output contract | **Kept** (§8.4). |
| Confidence / SampleCount / LastUpdated mandatory | **Kept** (§6). |
| "Observed" not "measured" naming | **Kept.** |
| TrackReconstructor | **Replaced** by §5.2 corner identity. |
| Setup Correlation Layer (V7) | **Replaced** by the §8 parameter interaction table, which needs no setup files. |

---

# 10. Calibration, not learning

What "learning" should mean here: the app knows *this car's* normal and adapts, instead of
applying universal thresholds. Achievable honestly as calibration.

Persist a small per `(car × track × driver)` baseline: per-corner-class means and spreads
for the §7 metrics, plus per-corner duration and exit speed. Store as a single JSON file
exe-relative, following the existing `AppDirPath()` convention, e.g.
`MotecDataAnalyser.baselines.json`.

- First session on a car/track: baselines are the session itself; confidence is capped and
  the report says so.
- Later sessions: thresholds drift toward the driver's own distribution instead of using
  population constants.
- Same user-perceived benefit as "it learns my car". Zero ML risk, fully explainable, and it
  satisfies the no-cloud / no-external-AI constraint.

This is not optional polish — §7's metrics are meaningless without a reference, so this is
load-bearing for the physics rules themselves.

---

# 11. Thresholds

New `[CornerSegmentation]` section in `MotecDataAnalyser.thresholds.ini`, following the
existing `[PhaseSegmentation]` pattern in
[MotecSetupForm.cpp:718-726](../../MotecSetupForm.cpp) (write) and
[MotecSetupForm.cpp:894-902](../../MotecSetupForm.cpp) (read). Auto-created with defaults if
absent; restart required after edits, same as today.

| Key | Default | Meaning |
|---|---|---|
| `Enabled` | 0 | master switch; off means no corner data is produced at all (§12.1) |
| `LatGMin` | 0.35 | `|latG|` below which a `|latG|` peak is not a corner (§5.2.1 step 3) |
| `LatGReleaseMin` | 0.20 | how far the smoothed trace must fall from a peak before the run edge stops walking inward (§5.2.1 step 5). Clamped to `LatGMin` if set higher. **Do not lower it to split corners** — measured on Road America it merged whole sectors (runs of 20–34 s) and made pooling worse |
| `MinDurationSec` | 1.20 | shorter runs are noise, not corners |
| `MergeGapSec` | 0.80 | two peaks closer than this are one corner |
| `SmoothSec` | 1.50 | moving-average window applied to `|latG|` before peak detection. **A time window, so it is speed-dependent** — tuned on a high-speed road course, see §5.2.1 |
| `PeakProminenceMin` | 0.45 | a saddle must fall this far (in g) below the smaller of its two peaks, or the peaks merge. The main defence against one long corner splitting into fragments |
| `MinSamples` | 25 | below this, the corner emits no symptom |
| `MinLapsReproduced` | 3 | below this, report as single observation, not tendency |
| `Tier2ConfidenceCap` | 0.65 | cap when corner identity is inferred |
| `HighLatGClassMin` | 0.90 | `|latG|` boundary for High corner class |
| `LowLatGClassMax` | 0.50 | `|latG|` boundary for Low corner class |
| `MatchToleranceM` | 80.0 | lap-to-lap apex-arc matching radius (§5.3.3). Must stay under half the smallest gap between adjacent corners — 226 m on the reference file |
| `MinLapsForTable` | 3 | a corner observed in fewer valid laps is dropped from the table **before** time shares are computed (§5.3.4) |
| `BaselineMinCorners` | 3 | distinct corners in a class before a baseline is valid (§7.2) |
| `BaselineMinLaps` | 3 | valid laps before a baseline is valid (§7.2) |
| `FlagSigma` | 2.0 | MAD-based deviation that flags a metric (§7.2) |
| `SteerUnstableMax` | 8.0 | steer spread (deg) above which a corner's rotation metrics are unreliable |
| `NetRecommendationMin` | *unset* | minimum normalised net score to recommend — **calibrate from §8.2 worked example plus real data; do not ship a guessed value** |
| `BenefitCostRatioMin` | 2.0 | minimum benefit/cost to recommend |
| `MaxRecommendationsPerParam` | 1 | never emit two actions on one parameter |

Keys are written and read in `MotecSetupForm.cpp` (`saveThresholds` / `loadThresholdsPart1`).
`NetRecommendationMin` is only written when it has been set, so that "absent" keeps meaning
"not chosen yet".

`LatGMin` assumes **g units** for `latG`. Confirm the unit the decoder delivers per
profile before setting it — AMS2 and AC EVO are not guaranteed to agree, and a 0.35 threshold
applied to a 0–9.81 scale detects nothing while a 3.5 threshold applied to a ±1 scale flags
every corner. Add a unit assertion to the segmentation test.

**AMS2 is confirmed in g** (measured lap min −2.73 / max +3.10 over 63 711 samples on the
reference file). A 3.10 g apex is implausible for a Ginetta G55 GT4, so the residual suspicion
is apex selection catching a transient (kerb strike or snap) rather than a scaling bug — worth a
steady-state guard so `cls` reflects corner load, but it is not a unit problem.

`netRecommendationMin` ships with no default on purpose. If the key is absent, the resolver
must not emit recommendations at all rather than fall back to a made-up number.

Resolver weights are **not** duplicated here — they come from `parameterInteractions` (§8.1),
overridable from `rules.json`. The existing `[SymptomWeights]` priority
(**INI > rules.json > `buildDefaults()`**) continues to govern the symptom catalog unchanged;
`parameterInteractions` is a separate table and does not read `[SymptomWeights]`.

---

# 12. Phasing

**Stage 2a — segmentation and evidence.**
Naming fix (§4) → `trackId`/`layoutId` derivation (§5.3.1) → position channels into `LapStats`
(§5.4) → `CornerSegmenter` Tier 1 and Tier 3 → `CornerStats` / `CornerEvidence` with `merge()`
per §5.3.2 → per-corner `DiagnosticFinding`s.
Deliverable: a per-corner table in `ReportSection::Diagnostics`, no recommendations yet.
This alone un-stubs `BrakeLockupInstabilityRule` and `ThermalDegradationRule`.

**Stage 2b — resolver and balance report.**
Author `parameterInteractions`
(~40 rows, full 20-parameter scope of §8.1) → scoring and decision rules (§8.2–8.3) →
`ReportSection::CornerBalance` plus all
downstream surfaces (§8.4) → calibrate `netRecommendationMin` from real data (§11).
Deliverable: the balanced lap recommendation with explicit trade-offs. **This is the feature
you asked for.**

**Stage 2c — calibration and anomaly.**
Baselines JSON (§10) → measured corner-time deficit replacing `timeShare` (§8.2 v2) →
lap-time deltas become reportable (§8.4) → narrow anomaly detection for "something changed"
(§2 table).

Tier 2 event-sequence identity is scheduled only if EVO file import proves important enough
to justify its alignment fragility. Tier 3 covers it adequately in the meantime.

## 12.1 Rollout and rollback

Stage 2 changes the report, so it needs an off switch:

- Gate the whole feature behind a `[CornerSegmentation] enabled=0` key, default **off** for the
  first release. When off, the code path is not entered and the report is byte-identical to
  today's — that is the regression test in §13, not an aspiration.
- Ship 2a with the section present but empty-by-default so the tab, JSON and tablet paths are
  exercised in the wild before 2b puts advice in them.
- `parameterInteractions` loads from `rules.json`; a malformed table must fail closed (no
  recommendations, one clear line in the report) rather than fall back to defaults that could
  be wrong.

## 12.2 Performance budget

Corner scoping multiplies accumulator work by corner count. Set a budget before implementing,
not after a user reports a slow import:

- ~20 corners × ~20 tracked channels × N laps of `StatSummary`/histogram updates per lap.
- `VelocityHistogram` is 41 `std::size_t` bins; per-corner copies are ~330 bytes each, so
  4 wheels × 20 corners × laps is the memory term to watch, not CPU.
- Budget: file import with Stage 2 enabled stays within 2× current import time on the largest
  existing fixture. Measure before/after on a real multi-stint file as part of 2a, and record
  the numbers in the PR.

**Measured (2a, 22-lap Road America AMS2 file, asserted by `test_corner_realfile.cpp`):**
off = 5000 ms, on = 5015 ms, **ratio 1.00** — the corner path is not measurable against parse
cost. The harness prints `import time` on every run so a regression is visible rather than
assumed. Note that `detectRuns()` is O(n·w) in the smoothing
pass and O(peaks²) in the merge loop; both are bounded (peaks ≤ corner count, `w` capped at 100
samples) and the cost is dominated by the existing parse.

---

# 13. Test plan

Follows the existing standalone-harness convention in `scripts/`
(`test_comparison_engine.cpp`, `test_pmr_feed.cpp`), registered in
[scripts/run_tests.ps1](../../scripts/run_tests.ps1) so it runs with the suite rather than
being a manual one-off.

- **Segmentation.** Synthetic lap with known corner plateaus (latG square waves) → assert corner
  count, that each run *brackets* its plateau, that runs do not overlap and are ordered, left/right
  classification, duration weighting sums to 1. Assert **properties, not exact sample indices**:
  runs are wider than their plateaus because the edges walk outward into the (faster) straight, so
  `sampleCount`, `durationSec` and `arcLengthM` all exceed the plateau's own values. Every synthetic
  lap must end with a trailing straight — peak detection needs a descent after the last plateau
  (§5.2.1).
- **Peak merging.** A 0.5 s dip between two plateaus must yield **one** corner (too short to
  survive `MergeGapSec`), a 1.5 s dip must yield **two**, and a shallow valley between two ramped
  peaks must yield **one** with a single apex sample (fails `PeakProminenceMin`). These three are
  the regression net for the merge rule; note that two *identical* plateaus need a longer dip to
  split than two unequal ones, because smoothing flattens the valley between equal peaks.
- **Negative control.** Run the real-file harness with `PeakProminenceMin` set above any latG in
  the file and assert the corner count actually drops. Five earlier controls were vacuous — they
  asserted things the code did regardless of the setting — so a control must assert a *change*.
- **Unit sanity.** Assert `cornerLatGMin` is interpreted in g for each profile (§11) — a
  profile delivering m/s² must fail the test, not silently detect nothing.
- **Tier degradation.** Same lap with position channels removed → assert Tier 3 buckets are
  produced and confidence is capped, never a silent empty result.
- **Track identity.** `"Silverstone GP"`, `"silverstone_gp"`, `"Silverstone  GP "` → same
  `trackId`; `"Unknown circuit"` → Tier 3 only with a caveat. Two layouts of one circuit with
  different arc lengths → different `layoutId`. A lap whose arc length is implausible (an out-lap)
  must not be the lap that stamps the session's `layoutId` (§5.3.1).
- **Cross-lap pooling.** Three laps of the same synthetic track → assert `poolCorners()` collapses
  them to one entry per corner and `lapsObserved == 3`; one lap with a skipped corner → assert no
  misalignment and a caveat is recorded. Pooling, not `std::map<CornerKey,…>`, is the identity
  mechanism for Tier 1 (§5.3.3).
- **Merge correctness.** Pool two `CornerStats` with known histograms → assert pooled
  `VelocityHistogram::stdDev()` equals the hand-computed value (catches a `sumSq` regression),
  and assert `merge()` is a no-op on mismatched keys.
- **Baseline support.** Two corners in a class with `baselineMinCorners = 3` → assert **no**
  verdict is emitted, and that no global fallback constant was used.
- **Parameter table integrity.** Load `parameterInteractions` → assert every parameter has both
  directions with non-empty edges; assert a one-directional parameter is excluded and appears
  under "Not evaluated". Malformed table → fail closed.
- **Resolver arithmetic.** The §8.2 two-corner fixture → assert `net(softer) == 0.228` and
  `net(stiffer) == −0.190` to `1e-9`. Companion fixture where the worsened symptom *is* present
  in a high-time-share corner → assert `softer` loses. Both are required: without the second,
  the suite cannot distinguish a working cost model from a missing one.
- **Silence.** Balanced fixture → assert the resolver emits **no** recommendation. This test
  matters as much as the ones that produce output.
- **Registry integrity.** Existing rule and diagnostic suites pass unchanged; lap-average
  sections byte-identical for a fixture file with the feature **off**, so Stage 2 is provably
  additive.
- **Downstream propagation.** Fixture with the feature on → assert `CornerBalance` appears in
  the report JSON, the tablet payload, and `validate_report_json.py`'s expected-section list.
  A section that reaches the memo but not the JSON is a silent data loss.

## 13.1 Real-file acceptance

Synthetic fixtures prove the arithmetic; they cannot prove corner detection works on real data.
Before closing 2a, run against at least one real file per profile that has position data and
assert: corner count is plausible for the track (not 3, not 90), corner names are stable when
the same file is parsed twice, and `timeShare` sums to 1.0. Record the corner list in the PR so
a human can eyeball it against the track layout.

This is automated as `scripts/test_corner_realfile.cpp`, registered in `scripts/run_tests.ps1`
with `NeedsDataFile`/`TakesSample` so it runs with the suite against a sample `.ld`. It asserts
the file-independent invariants (one `layoutId` per session, pooling collapses rather than
multiplies, shares sum to 1, names stable across two parses, import cost within budget) and
*prints* the corner list, drift and timings for the record.

### 2a acceptance record — AMS2, Road America

`data/samples/AMS2/Road_America_RCB_Ginetta_G55_GT4_Supercup_Fadoq_Race_2025-12-15T160616.ld`,
22 laps (20 with corners), Tier 1 Geometric, `trackId=road_america_rcb`, `layoutId=L26H6`
(1 distinct over 20 laps):

| Measure | Value |
|---|---|
| max corners in one lap | 13 (12 on 13 of the 20 laps) |
| pooled entries | 17 → 15 in the table at `MinLapsForTable=3` |
| corners reproduced in ≥ half the laps | 12 — Road America's corner count |
| lap time held by those corners | **93.8 %** |
| apex-arc drift lap-to-lap | avg 2 m, worst 8 m (tolerance 80 m) |
| smallest gap between adjacent corners | 226 m |
| negative control (`PeakProminenceMin=10 g`) | max 1 corner/lap — knobs are wired |

Corner names in first-seen order: `T1 … T13`. Two caveats recorded honestly: the per-lap count
is 12–13 rather than a flat 14 (Road America's T5/Corkscrew complex is detected as one corner on
most laps, and one high-`|latG|` kerb transient appears as a 3-lap artifact), and `smooth=1.50 s`
is tuned for this circuit type (§5.2.1).

AC EVO has no distance/position channel, so an EVO file must land on Tier 3. Running one to
prove the degradation path on real data is still outstanding.
