// =============================================================================
//  test_front_understeer_units.cpp - P1-1 regression harness.
//
//  FrontUndersteerRule used to divide its lateral-G evidence by 9.81 even
//  though lap.latG is already in g (conversionForChannel divides the raw m/s^2
//  channel by 9.80665 at import). A lap averaging 1.25 g printed "0.13 g".
//
//  The rule is driven through a hand-built DataProvider rather than a LapStats
//  so the test pins the units of the *evidence string* alone: the handling
//  sample pipeline that fills UndersteerIndicatorsEntryPct is out of scope.
//
//  Pure ASCII on purpose (bcc32c encodes narrow literals as CP1252).
//  This harness owns g_thresholds (analyze_motec_setup.cpp is not linked).
//  Exit code: 0 = all checks passed; 1 = at least one failure.
// =============================================================================

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "MotecSetupAnalyzer.h"   // Thresholds, g_thresholds, DataProvider, AnalysisAlias
#include "DiagnosticEngine.h"     // diag::FrontUndersteerRule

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

// Build a provider that satisfies FrontUndersteerRule's required channels and
// fires the detector: 60% entry-phase understeer samples, 40 samples, given latG.
static DataProvider makeUndersteerProvider(double latG) {
    DataProvider provider;
    provider.setValue(AnalysisAlias::UndersteerIndicatorsEntryPct, 60.0);
    provider.setValue(AnalysisAlias::HandlingSampleCountEntry, 40.0);
    provider.setValue(AnalysisAlias::LatGAvg, latG);
    return provider;
}

static std::string findEvidenceContaining(const std::vector<std::string>& evidence,
                                          const std::string& needle) {
    for (std::size_t i = 0; i < evidence.size(); ++i)
        if (evidence[i].find(needle) != std::string::npos) return evidence[i];
    return std::string();
}

// -----------------------------------------------------------------------------
// K. Lateral-G evidence is reported in g, not re-divided by 9.81
// -----------------------------------------------------------------------------
static void testFrontUndersteerLatGUnits() {
    section("K. FrontUndersteerRule lateral-G evidence units");

    const AnalysisSettings settings = buildDefaultAnalysisSettings();
    diag::FrontUndersteerRule rule;

    // 1.25 g is a realistic GT3 cornering mean; the old code printed 0.13 g.
    DataProvider provider = makeUndersteerProvider(1.25);
    DiagnosticFinding f = rule.evaluate(provider, settings);
    CHECK(!f.empty());
    CHECK(f.symptomId == "front_understeer_entry");

    std::string line = findEvidenceContaining(f.evidence, "Lateral G mean");
    CHECK(!line.empty());
    CHECK(line.find("1.25") != std::string::npos);
    CHECK(line.find("0.13") == std::string::npos);
    if (!line.empty()) std::printf("        evidence: %s\n", line.c_str());

    // A second, distinct value proves the number tracks the channel and is not
    // a constant that happens to contain "1.25".
    DataProvider provider2 = makeUndersteerProvider(0.85);
    DiagnosticFinding f2 = rule.evaluate(provider2, settings);
    CHECK(!f2.empty());
    std::string line2 = findEvidenceContaining(f2.evidence, "Lateral G mean");
    CHECK(line2.find("0.85") != std::string::npos);
    if (!line2.empty()) std::printf("        evidence: %s\n", line2.c_str());

    // Negative lateral G must still print a magnitude (std::abs), never "-1.25".
    DataProvider provider3 = makeUndersteerProvider(-1.25);
    DiagnosticFinding f3 = rule.evaluate(provider3, settings);
    CHECK(!f3.empty());
    std::string line3 = findEvidenceContaining(f3.evidence, "Lateral G mean");
    CHECK(line3.find("1.25") != std::string::npos);
    CHECK(line3.find("-1.25") == std::string::npos);

    // Sanity: the detection gate itself is unchanged - a low-load lap abstains.
    DataProvider provider4 = makeUndersteerProvider(0.10);
    CHECK(rule.evaluate(provider4, settings).empty());
}

int main() {
    std::printf("== FrontUndersteerRule lateral-G units regression ==\n");
    testFrontUndersteerLatGUnits();

    std::printf("\n%s -- %d checks, %d failures\n",
                (g_failures == 0) ? "ALL CHECKS PASSED" : "CHECKS FAILED",
                g_checks, g_failures);
    std::fflush(stdout);
    return (g_failures == 0) ? 0 : 1;
}
