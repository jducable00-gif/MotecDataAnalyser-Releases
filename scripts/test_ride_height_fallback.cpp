// =============================================================================
//  test_ride_height_fallback.cpp - P1-12 regression harness.
//
//  buildDataProviderFromLap() used to gate ALL four ride-height aliases on
//  "both rear corners present", and its axle-only fallback duplicated
//  aeroHeight0 -> FL+FR and aeroHeight1 -> RL+RR unconditionally. Two bugs:
//    * a per-corner feed that published FL/FR/RL but not RR fell through to
//      the axle duplication, so RR silently became the rear-axle mean and FL
//      was overwritten by the front-axle mean;
//    * the gate was all-or-nothing, so a single missing rear sensor lost the
//      front corners too.
//  The virtual Rake channel (mean(FL,FR) - mean(RL,RR)) then consumed values
//  that were structurally symmetric.
//
//  Layouts under test (both share the four aeroHeight slots):
//    per-corner: 0=FL 1=FR 2=RL 3=RR   (AMS2, R3E, Motec .ld)
//    axle-only : 0=front axle, 1=rear axle   (AC EVO rideHeight[2])
//
//  Pure ASCII on purpose (bcc32c encodes narrow literals as CP1252).
//  This harness owns g_thresholds (analyze_motec_setup.cpp is not linked).
//  Exit code: 0 = all checks passed; 1 = at least one failure.
// =============================================================================

#include <cmath>
#include <cstdio>
#include <string>

#include "MotecSetupAnalyzer.h"   // LapStats, Thresholds, g_thresholds, DataProvider
#include "RuleConfig.h"           // RuleConfig::loadChannelMappings (test H)

Thresholds g_thresholds = Thresholds();

static int g_checks = 0;
static int g_failures = 0;

static void section(const char* name) {
    std::printf("\n--- %s ---\n", name);
    std::fflush(stdout);
}

static void check(bool cond, const char* what, int line) {
    ++g_checks;
    if (cond) {
        std::printf("  PASS  %s\n", what);
    } else {
        ++g_failures;
        std::printf("  FAIL  %s   (line %d)\n", what, line);
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

static void addSamples(StatSummary& s, double value, std::size_t n = 5) {
    for (std::size_t i = 0; i < n; ++i) s.add(value);
}

// Load mapping.json so the virtual Rake channel is registered, exactly like
// evaluateLapWithRules() does in the app.
static const char* kMappingPath = "..\\MotecDataAnalyser.mapping.json";

static void attachRake(DataProvider& provider) {
    RuleConfig::instance().loadChannelMappings(kMappingPath);
    provider.setChannelMappings(RuleConfig::instance().channelMappings());
}

struct RideHeights {
    double fl = 0.0, fr = 0.0, rl = 0.0, rr = 0.0;
    bool hasFl = false, hasFr = false, hasRl = false, hasRr = false;
};

static bool readAll(const DataProvider& p, RideHeights& out) {
    out = RideHeights();
    out.hasFl = p.getValue(AnalysisAlias::RideHeightFL, out.fl);
    out.hasFr = p.getValue(AnalysisAlias::RideHeightFR, out.fr);
    out.hasRl = p.getValue(AnalysisAlias::RideHeightRL, out.rl);
    out.hasRr = p.getValue(AnalysisAlias::RideHeightRR, out.rr);
    return out.hasFl && out.hasFr && out.hasRl && out.hasRr;
}

static bool nearEq(double a, double b) { return std::fabs(a - b) < 1e-9; }

// -----------------------------------------------------------------------------
// A. Per-corner layout is passed through untouched
// -----------------------------------------------------------------------------
static void testPerCornerPassthrough() {
    section("A. Per-corner feed: each corner keeps its own channel");

    LapStats lap;
    lap.rideHeightUnit = RideHeightUnit::Millimeters;
    addSamples(lap.aeroHeight0, 30.0);   // FL
    addSamples(lap.aeroHeight1, 31.0);   // FR
    addSamples(lap.aeroHeight2, 90.0);   // RL
    addSamples(lap.aeroHeight3, 92.0);   // RR

    DataProvider provider = buildDataProviderFromLap(lap);
    attachRake(provider);
    RideHeights h;
    CHECK(readAll(provider, h));
    CHECK(nearEq(h.fl, 30.0));
    CHECK(nearEq(h.fr, 31.0));
    CHECK(nearEq(h.rl, 90.0));
    CHECK(nearEq(h.rr, 92.0));
    // The old axle duplication made FL == FR; assert the asymmetry survives.
    CHECK(!nearEq(h.fl, h.fr));
    CHECK(!nearEq(h.rl, h.rr));

    double rake = 0.0;
    CHECK(provider.getValue(AnalysisAlias::Rake, rake));
    CHECK(nearEq(rake, (30.0 + 31.0) / 2.0 - (90.0 + 92.0) / 2.0));
    std::printf("        rake = %.3f mm\n", rake);
}

// -----------------------------------------------------------------------------
// B. One missing rear corner falls back to ITS OWN axle, not to axle duplication
// -----------------------------------------------------------------------------
static void testMissingRearRight() {
    section("B. FL/FR/RL present, RR missing: RR takes the rear axle mean");

    LapStats lap;
    lap.rideHeightUnit = RideHeightUnit::Millimeters;
    addSamples(lap.aeroHeight0, 30.0);   // FL
    addSamples(lap.aeroHeight1, 34.0);   // FR
    addSamples(lap.aeroHeight2, 90.0);   // RL
    // aeroHeight3 (RR) never fed

    DataProvider provider = buildDataProviderFromLap(lap);
    attachRake(provider);
    RideHeights h;
    CHECK(readAll(provider, h));
    // Regression: the old code overwrote FL/FR with the front-axle mean and
    // dropped RL in favour of the rear-axle mean.
    CHECK(nearEq(h.fl, 30.0));
    CHECK(nearEq(h.fr, 34.0));
    CHECK(nearEq(h.rl, 90.0));
    CHECK(nearEq(h.rr, 90.0));   // rear axle mean == RL, the only rear sample

    double rake = 0.0;
    CHECK(provider.getValue(AnalysisAlias::Rake, rake));
    CHECK(nearEq(rake, 32.0 - 90.0));
    std::printf("        rake = %.3f mm (front mean 32, rear mean 90)\n", rake);
}

// -----------------------------------------------------------------------------
// C. One missing front corner falls back to the front axle mean
// -----------------------------------------------------------------------------
static void testMissingFrontLeft() {
    section("C. FR/RL/RR present, FL missing: FL takes the front axle mean");

    LapStats lap;
    lap.rideHeightUnit = RideHeightUnit::Millimeters;
    addSamples(lap.aeroHeight1, 40.0);   // FR
    addSamples(lap.aeroHeight2, 90.0);   // RL
    addSamples(lap.aeroHeight3, 94.0);   // RR

    DataProvider provider = buildDataProviderFromLap(lap);
    RideHeights h;
    CHECK(readAll(provider, h));
    CHECK(nearEq(h.fl, 40.0));   // front axle mean == FR
    CHECK(nearEq(h.fr, 40.0));
    CHECK(nearEq(h.rl, 90.0));
    CHECK(nearEq(h.rr, 94.0));
}

// -----------------------------------------------------------------------------
// D. Only slots 0/1 carry data: the feed is read as axle-only
// -----------------------------------------------------------------------------
// A per-corner feed whose rear sensors are entirely missing is structurally
// identical to AC EVO's axle-only feed, so the axle reading wins. What must NOT
// happen (the old behaviour) is that the whole ride-height block is dropped
// because one gate failed: whatever the sim published is still reported.
static void testMissingWholeRearAxle() {
    section("D. Slots 2/3 empty: read as axle-only");

    LapStats lap;
    lap.rideHeightUnit = RideHeightUnit::Millimeters;
    addSamples(lap.aeroHeight0, 30.0);   // front axle
    addSamples(lap.aeroHeight1, 32.0);   // rear axle

    DataProvider provider = buildDataProviderFromLap(lap);
    attachRake(provider);
    RideHeights h;
    CHECK(readAll(provider, h));
    CHECK(nearEq(h.fl, 30.0) && nearEq(h.fr, 30.0));
    CHECK(nearEq(h.rl, 32.0) && nearEq(h.rr, 32.0));
    double rake = 0.0;
    CHECK(provider.getValue(AnalysisAlias::Rake, rake));
    CHECK(nearEq(rake, -2.0));
}

// -----------------------------------------------------------------------------
// E. Axle-only layout (AC EVO rideHeight[2]) keeps its front/rear duplication
// -----------------------------------------------------------------------------
static void testAxleOnlyLayout() {
    section("E. Axle-only feed: slot 0 -> FL/FR, slot 1 -> RL/RR");

    LapStats lap;
    lap.rideHeightUnit = RideHeightUnit::Centimeters;
    addSamples(lap.aeroHeight0, 3.0);    // front axle, cm
    addSamples(lap.aeroHeight1, 9.0);    // rear axle, cm

    DataProvider provider = buildDataProviderFromLap(lap);
    attachRake(provider);
    RideHeights h;
    CHECK(readAll(provider, h));
    CHECK(nearEq(h.fl, 30.0));   // cm -> mm
    CHECK(nearEq(h.fr, 30.0));
    CHECK(nearEq(h.rl, 90.0));
    CHECK(nearEq(h.rr, 90.0));

    double rake = 0.0;
    CHECK(provider.getValue(AnalysisAlias::Rake, rake));
    CHECK(nearEq(rake, 30.0 - 90.0));
}

// -----------------------------------------------------------------------------
// F. Axle-only feed with only one axle: the other axle stays unset
// -----------------------------------------------------------------------------
static void testAxleOnlyFrontOnly() {
    section("F. Axle-only feed with a front axle only");

    LapStats lap;
    lap.rideHeightUnit = RideHeightUnit::Centimeters;
    addSamples(lap.aeroHeight0, 3.0);    // front axle only

    DataProvider provider = buildDataProviderFromLap(lap);
    RideHeights h;
    CHECK(readAll(provider, h) == false);
    CHECK(h.hasFl && h.hasFr);
    CHECK(!h.hasRl && !h.hasRr);
}

// -----------------------------------------------------------------------------
// G. No ride-height channel at all (PMR): nothing set, rake abstains
// -----------------------------------------------------------------------------
static void testNoRideHeights() {
    section("G. Feed without ride heights: nothing set");

    LapStats lap;
    DataProvider provider = buildDataProviderFromLap(lap);
    attachRake(provider);
    RideHeights h;
    CHECK(readAll(provider, h) == false);
    double rake = 0.0;
    CHECK(provider.getValue(AnalysisAlias::Rake, rake) == false);
}

// -----------------------------------------------------------------------------
// H. mapping.json Rake row resolves through the provider
// -----------------------------------------------------------------------------
static void testRakeThroughMapping() {
    section("H. Rake resolves via mapping.json on a per-corner lap");

    if (RuleConfig::instance().loadChannelMappings(kMappingPath) != RuleLoadStatus::Ok) {
        std::printf("  SKIP  %s not reachable from the harness cwd\n", kMappingPath);
        return;
    }

    LapStats lap;
    lap.rideHeightUnit = RideHeightUnit::Millimeters;
    addSamples(lap.aeroHeight0, 30.0);
    addSamples(lap.aeroHeight1, 30.0);
    addSamples(lap.aeroHeight2, 80.0);
    addSamples(lap.aeroHeight3, 80.0);

    DataProvider provider = buildDataProviderFromLap(lap);
    attachRake(provider);
    double rake = 0.0;
    CHECK(provider.getValue(AnalysisAlias::Rake, rake));
    CHECK(nearEq(rake, -50.0));
    std::printf("        rake = %.3f mm\n", rake);
}

int main() {
    std::printf("== Ride-height per-corner fallback regression (P1-12) ==\n");
    testPerCornerPassthrough();
    testMissingRearRight();
    testMissingFrontLeft();
    testMissingWholeRearAxle();
    testAxleOnlyLayout();
    testAxleOnlyFrontOnly();
    testNoRideHeights();
    testRakeThroughMapping();

    std::printf("\n%s -- %d checks, %d failures\n",
                (g_failures == 0) ? "ALL CHECKS PASSED" : "CHECKS FAILED",
                g_checks, g_failures);
    std::fflush(stdout);
    return (g_failures == 0) ? 0 : 1;
}
