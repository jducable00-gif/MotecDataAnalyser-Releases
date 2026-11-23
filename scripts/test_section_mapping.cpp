// =============================================================================
//  test_section_mapping.cpp - P2-5 / P2-7 harness.
//
//  mapAnalysisResultToReportSection() decides which report tab a rule finding
//  lands on. normalizeCategoryName() uppercased but never stripped separators,
//  so every multi-word spelling documented in docs/NEW_ALERT_PROCEDURE.md
//  ("Engine Cooling", "engine_cooling") fell through to ReportSection::General
//  and the COOLING / DAMPER / TRACTION / STEERING aliases were only reachable
//  via their space-free spellings.
//
//  Pure ASCII on purpose (bcc32c encodes narrow literals as CP1252).
//  This harness owns g_thresholds (analyze_motec_setup.cpp is not linked).
//  Exit code: 0 = all checks passed; 1 = at least one failure.
// =============================================================================

#include <cstdio>
#include <string>

#include "MotecSetupAnalyzer.h"   // AnalysisResult, ReportSection, mapper

Thresholds g_thresholds = Thresholds();

static int g_checks = 0;
static int g_failures = 0;

static void section(const char* name) {
    std::printf("\n--- %s ---\n", name);
    std::fflush(stdout);
}

static const char* sectionName(ReportSection s) {
    switch (s) {
        case ReportSection::Summary:       return "Summary";
        case ReportSection::EngineCooling: return "EngineCooling";
        case ReportSection::Tyre:          return "Tyre";
        case ReportSection::Brake:         return "Brake";
        case ReportSection::Suspension:    return "Suspension";
        case ReportSection::Handling:      return "Handling";
        default:                           return "General";
    }
}

static void checkSection(const char* category, ReportSection expected, int line) {
    AnalysisResult r;
    r.category = category;
    const ReportSection got = mapAnalysisResultToReportSection(r);
    ++g_checks;
    if (got == expected) {
        std::printf("  PASS  \"%s\" -> %s\n", category, sectionName(got));
    } else {
        ++g_failures;
        std::printf("  FAIL  \"%s\" -> %s (expected %s)   (line %d)\n",
                    category, sectionName(got), sectionName(expected), line);
    }
}
#define CHECK_SECTION(cat, expected) checkSection((cat), (expected), __LINE__)

int main() {
    std::printf("== AnalysisResult category -> ReportSection mapping ==\n");

    section("A. Categories the shipped rules actually emit");
    CHECK_SECTION("Engine", ReportSection::EngineCooling);
    CHECK_SECTION("Brake",  ReportSection::Brake);
    CHECK_SECTION("Tyres",  ReportSection::Tyre);
    CHECK_SECTION("Handling", ReportSection::Handling);

    section("B. Case is ignored");
    CHECK_SECTION("engine", ReportSection::EngineCooling);
    CHECK_SECTION("BRAKES", ReportSection::Brake);
    CHECK_SECTION("tYrEs",  ReportSection::Tyre);

    section("C. Documented aliases (docs/NEW_ALERT_PROCEDURE.md)");
    CHECK_SECTION("Cooling",     ReportSection::EngineCooling);
    CHECK_SECTION("Tyre",        ReportSection::Tyre);
    CHECK_SECTION("Tires",       ReportSection::Tyre);
    CHECK_SECTION("Brakes",      ReportSection::Brake);
    CHECK_SECTION("Suspension",  ReportSection::Suspension);
    CHECK_SECTION("Damper",      ReportSection::Suspension);
    CHECK_SECTION("Steering",    ReportSection::Handling);
    CHECK_SECTION("Traction",    ReportSection::Handling);

    section("D. Multi-word spellings (regression: P2-5 separator strip)");
    CHECK_SECTION("Engine Cooling", ReportSection::EngineCooling);
    CHECK_SECTION("engine cooling", ReportSection::EngineCooling);
    CHECK_SECTION("engine_cooling", ReportSection::EngineCooling);
    CHECK_SECTION("Engine-Cooling", ReportSection::EngineCooling);
    CHECK_SECTION("  Tyres  ",      ReportSection::Tyre);

    section("E. Unknown and empty fall back to General");
    CHECK_SECTION("",          ReportSection::General);
    CHECK_SECTION("Aerodynamics", ReportSection::General);
    CHECK_SECTION("EngineOil", ReportSection::General);

    std::printf("\n%s -- %d checks, %d failures\n",
                (g_failures == 0) ? "ALL CHECKS PASSED" : "CHECKS FAILED",
                g_checks, g_failures);
    std::fflush(stdout);
    return (g_failures == 0) ? 0 : 1;
}
