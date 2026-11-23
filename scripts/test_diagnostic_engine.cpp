// P2-7 regression: the diag:: detectors that comparison_engine never fires.
//
// comparison_engine asserts on findings for exactly three symptom ids
// (rear_traction_loss_on_exit, brake_instability, bumpstop_engagement). The
// other five detectors -- FrontUndersteerRule, RearOversteerRule,
// DamperAsymmetryRule, DamperHighSpeedShareRule and ThermalDegradationRule --
// had no test that could observe them at all. That is the same class of hole
// that let P0-1 (RearOversteerRule never fetching LatGAvg) sit unnoticed: a
// detector whose required channel is never populated is indistinguishable from
// a detector whose trigger condition is never met, unless a test drives it to
// the firing branch.
//
// Each detector here is driven three ways: fires, correct severity split at
// its Critical threshold, and abstains below its detect gate. Plus a catalog
// guard: every symptom id a detector can emit must exist in RuleConfig with at
// least one cause, because the report renders rankedCauses.
//
// Pure ASCII. Owns g_thresholds (MotecSetupAnalyzer.h declares it extern).

#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "MotecSetupAnalyzer.h"
#include "DiagnosticEngine.h"
#include "RuleConfig.h"

Thresholds g_thresholds;

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond) do { \
    ++g_checks; \
    if (!(cond)) { \
        ++g_failures; \
        std::printf("FAIL [%s:%d] %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static void section(const char* name) { std::printf("\n== %s ==\n", name); }

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
static const DiagnosticFinding* findById(const std::vector<DiagnosticFinding>& v,
                                         const char* id) {
    for (std::size_t i = 0; i < v.size(); ++i)
        if (v[i].symptomId == id) return &v[i];
    return nullptr;
}

static void fill(StatSummary& s, double value, int n = 10) {
    for (int i = 0; i < n; ++i) s.add(value);
}

// Feed a velocity histogram directly. Going through DamperWheelStats::addSample
// would require synthesising a travel/time series whose derived velocities are
// an implementation detail; the detectors consume the histogram, so the
// histogram is what the fixture should control.
static void fillHistogram(VelocityHistogram& h, double value, int n) {
    for (int i = 0; i < n; ++i) h.add(value);
}

// A lap with nothing populated: every alias absent, so every detector abstains.
static LapStats makeEmptyLap() {
    LapStats lap;
    lap.lapNumber = 1;
    lap.rowCount  = 500;
    return lap;
}

static std::vector<DiagnosticFinding> run(const LapStats& lap,
                                          ReportLanguage lang = ReportLanguage::English) {
    AnalysisSettings settings;
    settings.language = lang;
    return diag::evaluateLapWithDiagnostics(lap, settings);
}

// ---------------------------------------------------------------------------
// A. Registry integrity
// ---------------------------------------------------------------------------
static void testRegistry() {
    section("A: registry");

    DiagnosticRegistry reg = diag::buildDefaultDiagnosticRegistry();
    CHECK(!reg.empty());
    // 7 real detectors + the Phase-4 thermal stub. If a detector is added or
    // silently dropped from the builder, the Diagnostics tab changes without
    // anyone deciding it should.
    CHECK(reg.rules.size() == 8u);

    // An empty lap must produce no findings at all: abstention, not zero-value
    // guesses. This is the "no silent gap" contract.
    CHECK(run(makeEmptyLap()).empty());
}

// ---------------------------------------------------------------------------
// B. FrontUndersteerRule (detector #2)
// ---------------------------------------------------------------------------
static void testFrontUndersteer() {
    section("B: FrontUndersteerRule");

    // 4 of 10 entry samples flagged => 40% >= understeerDetectMinPct (30),
    // below understeerCriticalPct (70) => Warning.
    LapStats lap = makeEmptyLap();
    for (int i = 0; i < 10; ++i)
        lap.cornerEntry.addIndicator(/*understeer*/ i < 4, /*oversteer*/ false,
                                     false, false, std::numeric_limits<double>::quiet_NaN());
    fill(lap.latG, 1.0);

    const std::vector<DiagnosticFinding> f = run(lap);
    const DiagnosticFinding* u = findById(f, "front_understeer_entry");
    CHECK(u != 0);
    if (u) {
        CHECK(u->severity == AnalysisSeverity::Warning);
        CHECK(!u->evidence.empty());
        CHECK(!u->rankedCauses.empty());
        CHECK(!u->dataQualityLabel.empty());
        CHECK(u->confidence > 0.0 && u->confidence <= 1.0);
    }

    // Above understeerCriticalPct (70) the finding must escalate.
    LapStats hot = makeEmptyLap();
    for (int i = 0; i < 10; ++i)
        hot.cornerEntry.addIndicator(i < 9, false, false, false,
                                     std::numeric_limits<double>::quiet_NaN());
    fill(hot.latG, 1.0);
    const std::vector<DiagnosticFinding> hf = run(hot);
    const DiagnosticFinding* h = findById(hf, "front_understeer_entry");
    CHECK(h != 0);
    if (h) CHECK(h->severity == AnalysisSeverity::Critical);

    // Below the detect gate (2 of 10 = 20% < 30%) => abstain.
    LapStats cold = makeEmptyLap();
    for (int i = 0; i < 10; ++i)
        cold.cornerEntry.addIndicator(i < 2, false, false, false,
                                      std::numeric_limits<double>::quiet_NaN());
    fill(cold.latG, 1.0);
    CHECK(findById(run(cold), "front_understeer_entry") == 0);

    // Straight-line noise: indicators present but no lateral load => abstain.
    LapStats noLat = makeEmptyLap();
    for (int i = 0; i < 10; ++i)
        noLat.cornerEntry.addIndicator(true, false, false, false,
                                       std::numeric_limits<double>::quiet_NaN());
    fill(noLat.latG, 0.1);
    CHECK(findById(run(noLat), "front_understeer_entry") == 0);

    // No entry-phase samples at all => the alias is absent => abstain.
    LapStats noEntry = makeEmptyLap();
    fill(noEntry.latG, 1.0);
    CHECK(findById(run(noEntry), "front_understeer_entry") == 0);
}

// ---------------------------------------------------------------------------
// C. RearOversteerRule (detector #3) -- the P0-1 detector
// ---------------------------------------------------------------------------
static void testRearOversteer() {
    section("C: RearOversteerRule");

    // 4 of 10 exit samples flagged => 40% >= oversteerDetectMinPct (25),
    // below oversteerCriticalPct (60) => Warning.
    LapStats lap = makeEmptyLap();
    for (int i = 0; i < 10; ++i)
        lap.cornerExit.addIndicator(false, /*oversteer*/ i < 4, false, false,
                                    std::numeric_limits<double>::quiet_NaN());
    fill(lap.latG, 1.0);

    const std::vector<DiagnosticFinding> f = run(lap);
    const DiagnosticFinding* o = findById(f, "rear_oversteer_entry");
    CHECK(o != 0);
    if (o) {
        CHECK(o->severity == AnalysisSeverity::Warning);
        CHECK(!o->rankedCauses.empty());
        // P0-1 was exactly this: LatGAvg was never fetched, so the detector
        // could not reach its trigger. It must be in the required set.
        const ChannelRequirements req =
            diag::RearOversteerRule().channelRequirements();
        bool latGRequired = false;
        for (std::size_t i = 0; i < req.required.size(); ++i)
            if (req.required[i] == AnalysisAlias::LatGAvg) latGRequired = true;
        CHECK(latGRequired);
    }

    // Above oversteerCriticalPct (60) => Critical.
    LapStats hot = makeEmptyLap();
    for (int i = 0; i < 10; ++i)
        hot.cornerExit.addIndicator(false, i < 8, false, false,
                                    std::numeric_limits<double>::quiet_NaN());
    fill(hot.latG, 1.0);
    const std::vector<DiagnosticFinding> hf2 = run(hot);
    const DiagnosticFinding* h = findById(hf2, "rear_oversteer_entry");
    CHECK(h != 0);
    if (h) CHECK(h->severity == AnalysisSeverity::Critical);

    // Below the detect gate (2 of 10 = 20% < 25%) => abstain.
    LapStats cold = makeEmptyLap();
    for (int i = 0; i < 10; ++i)
        cold.cornerExit.addIndicator(false, i < 2, false, false,
                                     std::numeric_limits<double>::quiet_NaN());
    fill(cold.latG, 1.0);
    CHECK(findById(run(cold), "rear_oversteer_entry") == 0);

    // ABS active above absConfounderMinPct (15) must be reported as a
    // confounder, not silently folded into the confidence score.
    LapStats absLap = makeEmptyLap();
    for (int i = 0; i < 10; ++i)
        absLap.cornerExit.addIndicator(false, true, false, false,
                                       std::numeric_limits<double>::quiet_NaN());
    fill(absLap.latG, 1.0);
    fill(absLap.absActive, 40.0);
    const std::vector<DiagnosticFinding> af = run(absLap);
    const DiagnosticFinding* a = findById(af, "rear_oversteer_entry");
    CHECK(a != 0);
    if (a) CHECK(!a->confounders.empty());

    // ABS below the confounder gate must NOT add one.
    LapStats absLow = makeEmptyLap();
    for (int i = 0; i < 10; ++i)
        absLow.cornerExit.addIndicator(false, true, false, false,
                                       std::numeric_limits<double>::quiet_NaN());
    fill(absLow.latG, 1.0);
    fill(absLow.absActive, 5.0);
    const std::vector<DiagnosticFinding> alf = run(absLow);
    const DiagnosticFinding* al = findById(alf, "rear_oversteer_entry");
    CHECK(al != 0);
    if (al) CHECK(al->confounders.empty());
}

// ---------------------------------------------------------------------------
// D. DamperAsymmetryRule (detector #6)
//
// computeDamperMetrics() splits at +/-damperLowSpeedThreshold (50 mm/s) on bin
// centres, so +30 is low-speed bump and -20 is low-speed rebound. Keeping every
// sample inside the low-speed band isolates asymmetry from high-speed share.
// ---------------------------------------------------------------------------
static void fillFrontDamper(LapStats& lap, int bumpSamples, int reboundSamples) {
    fillHistogram(lap.damperLF.histogram, 30.0, bumpSamples);
    fillHistogram(lap.damperLF.histogram, -20.0, reboundSamples);
    fillHistogram(lap.damperRF.histogram, 30.0, bumpSamples);
    fillHistogram(lap.damperRF.histogram, -20.0, reboundSamples);
}

static void testDamperAsymmetry() {
    section("D: DamperAsymmetryRule");

    // 30 bump / 10 rebound => 75% - 25% = 50 pts. Above the 8 pt gate and above
    // 2x the gate => Critical, bump-dominant.
    LapStats bump = makeEmptyLap();
    fillFrontDamper(bump, 30, 10);
    const std::vector<DiagnosticFinding> bpf = run(bump);
    const DiagnosticFinding* b = findById(bpf, "damper_asymmetry_bump");
    CHECK(b != 0);
    if (b) {
        CHECK(b->severity == AnalysisSeverity::Critical);
        CHECK(!b->rankedCauses.empty());
    }

    // Rebound-dominant must pick the rebound symptom, not the bump one.
    LapStats rebound = makeEmptyLap();
    fillFrontDamper(rebound, 10, 30);
    const std::vector<DiagnosticFinding> rf = run(rebound);
    CHECK(findById(rf, "damper_asymmetry_rebound") != 0);
    CHECK(findById(rf, "damper_asymmetry_bump") == 0);

    // 11 bump / 9 rebound => 55% - 45% = 10 pts: past the 8 pt gate, under 2x
    // (16) => Warning.
    LapStats mild = makeEmptyLap();
    fillFrontDamper(mild, 11, 9);
    const std::vector<DiagnosticFinding> mf = run(mild);
    const DiagnosticFinding* m = findById(mf, "damper_asymmetry_bump");
    CHECK(m != 0);
    if (m) CHECK(m->severity == AnalysisSeverity::Warning);

    // Balanced => asymmetry 0 => abstain.
    LapStats balanced = makeEmptyLap();
    fillFrontDamper(balanced, 20, 20);
    const std::vector<DiagnosticFinding> bf = run(balanced);
    CHECK(findById(bf, "damper_asymmetry_bump") == 0);
    CHECK(findById(bf, "damper_asymmetry_rebound") == 0);

    // Below minDamperSamples (20) the axle metric is not computed, so the
    // required alias is absent and the detector abstains rather than reporting
    // an asymmetry derived from a handful of samples.
    LapStats thin = makeEmptyLap();
    fillFrontDamper(thin, 6, 2);
    const std::vector<DiagnosticFinding> tf = run(thin);
    CHECK(findById(tf, "damper_asymmetry_bump") == 0);
    CHECK(findById(tf, "damper_asymmetry_rebound") == 0);
}

// ---------------------------------------------------------------------------
// E. DamperHighSpeedShareRule (detector #7)
// ---------------------------------------------------------------------------
static void testDamperHighSpeedShare() {
    section("E: DamperHighSpeedShareRule");

    // Front: 15 samples at +100 (high-speed bump) / 25 at -20 => 37.5% share,
    // above damperHighSpeedShareMax (25) and below 2x (50) => Warning.
    LapStats lap = makeEmptyLap();
    fillHistogram(lap.damperLF.histogram, 100.0, 15);
    fillHistogram(lap.damperLF.histogram, -20.0, 25);
    fillHistogram(lap.damperRF.histogram, 100.0, 15);
    fillHistogram(lap.damperRF.histogram, -20.0, 25);

    const std::vector<DiagnosticFinding> hf = run(lap);
    const DiagnosticFinding* hs = findById(hf, "damper_high_speed_share");
    CHECK(hs != 0);
    if (hs) {
        CHECK(hs->severity == AnalysisSeverity::Warning);
        CHECK(!hs->rankedCauses.empty());
    }

    // Rear-dominant share (> 1.3x front) is reported as low-speed stiffness,
    // which is a different catalog entry with different causes.
    LapStats rearDom = makeEmptyLap();
    fillHistogram(rearDom.damperLF.histogram, 100.0, 15);
    fillHistogram(rearDom.damperLF.histogram, -20.0, 25);
    fillHistogram(rearDom.damperRF.histogram, 100.0, 15);
    fillHistogram(rearDom.damperRF.histogram, -20.0, 25);
    fillHistogram(rearDom.damperLR.histogram, 100.0, 25);
    fillHistogram(rearDom.damperLR.histogram, -20.0, 15);
    fillHistogram(rearDom.damperRR.histogram, 100.0, 25);
    fillHistogram(rearDom.damperRR.histogram, -20.0, 15);

    const std::vector<DiagnosticFinding> rdf = run(rearDom);
    CHECK(findById(rdf, "damper_low_speed_stiff") != 0);
    CHECK(findById(rdf, "damper_high_speed_share") == 0);

    // 5 of 40 at high speed => 12.5% < 25 => abstain.
    LapStats cold = makeEmptyLap();
    fillHistogram(cold.damperLF.histogram, 100.0, 5);
    fillHistogram(cold.damperLF.histogram, -20.0, 35);
    fillHistogram(cold.damperRF.histogram, 100.0, 5);
    fillHistogram(cold.damperRF.histogram, -20.0, 35);
    CHECK(findById(run(cold), "damper_high_speed_share") == 0);
}

// ---------------------------------------------------------------------------
// F. ThermalDegradationRule (detector #8) -- documented Phase-4 stub
// ---------------------------------------------------------------------------
static void testThermalStub() {
    section("F: ThermalDegradationRule stub");

    // Fully populated tyre temps: the stub must still abstain. If someone
    // implements it, this check is the tripwire that says the stub contract and
    // its documentation changed together.
    LapStats lap = makeEmptyLap();
    fill(lap.tyreInnerTempLF, 90.0); fill(lap.tyreOuterTempLF, 80.0);
    fill(lap.tyreInnerTempRF, 90.0); fill(lap.tyreOuterTempRF, 80.0);
    fill(lap.waterTemp, 110.0);      fill(lap.oilTemp, 130.0);
    CHECK(findById(run(lap), "thermal_degradation_across_laps") == 0);
}

// ---------------------------------------------------------------------------
// G. Every emitted symptom id must exist in the catalog with causes
//
// The report renders finding.rankedCauses. A detector that emits an id the
// catalog does not know produces a finding with no causes -- a blank advice
// block the user sees as "nothing to fix".
// ---------------------------------------------------------------------------
static void testCatalogCoverage() {
    section("G: detector -> catalog coverage");

    RuleConfig::instance().resetToDefaults();

    const char* emitted[] = {
        "rear_traction_loss_on_exit",
        "front_understeer_entry",
        "rear_oversteer_entry",
        "brake_instability",
        "bumpstop_engagement",
        "damper_asymmetry_bump",
        "damper_asymmetry_rebound",
        "damper_high_speed_share",
        "damper_low_speed_stiff",
    };

    DataProvider emptyProvider;
    for (std::size_t i = 0; i < sizeof(emitted) / sizeof(emitted[0]); ++i) {
        const RuleSymptom* sym = diag::findSymptom(emitted[i]);
        CHECK(sym != 0);
        if (!sym) continue;
        CHECK(!sym->causes.empty());
        // rankCauses must return the full cause list for a mid-range confidence.
        const std::vector<CauseEntry> ranked =
            diag::rankCauses(emitted[i], emptyProvider, 0.5);
        CHECK(ranked.size() == sym->causes.size());
    }
}

// ---------------------------------------------------------------------------
// H. Localised evidence strings
// ---------------------------------------------------------------------------
static void testLocalisation() {
    section("H: evidence localisation");

    LapStats lap = makeEmptyLap();
    for (int i = 0; i < 10; ++i)
        lap.cornerEntry.addIndicator(i < 6, false, false, false,
                                     std::numeric_limits<double>::quiet_NaN());
    fill(lap.latG, 1.0);

    const std::vector<DiagnosticFinding> enf = run(lap, ReportLanguage::English);
    const std::vector<DiagnosticFinding> frf = run(lap, ReportLanguage::French);
    const DiagnosticFinding* en = findById(enf, "front_understeer_entry");
    const DiagnosticFinding* fr = findById(frf, "front_understeer_entry");
    CHECK(en != 0 && fr != 0);
    if (en && fr) {
        CHECK(!en->evidence.empty() && !fr->evidence.empty());
        CHECK(en->evidence.size() == fr->evidence.size());
        // The wording must actually differ, otherwise the tr() lambda is a no-op.
        CHECK(en->evidence[0] != fr->evidence[0]);
        CHECK(en->phaseWindow != fr->phaseWindow);
    }
}

int main() {
    std::printf("== diagnostic engine (P2-7) ==\n");
    testRegistry();
    testFrontUndersteer();
    testRearOversteer();
    testDamperAsymmetry();
    testDamperHighSpeedShare();
    testThermalStub();
    testCatalogCoverage();
    testLocalisation();
    std::printf("\n%d/%d checks passed\n", g_checks - g_failures, g_checks);
    return g_failures == 0 ? 0 : 1;
}
