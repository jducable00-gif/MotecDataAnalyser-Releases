// P2-6 regression: presentation labels for the diagnostic catalog ids.
//
// Two failure modes this guards:
//   1. The catalog (RuleConfig::buildDefaults) grows a symptom / cause /
//      adjustment id and the French tables silently stop covering it, so the
//      French report shows "Camber Too Negative" again. Walking the live
//      catalog rather than a hand-copied list means the drift fails here.
//   2. The AnalysisAlias enum grows and analysisAliasNames() no longer lines up
//      with it, so the diagnostics block prints the wrong channel name.
//
// Pure ASCII. Owns g_thresholds (MotecSetupAnalyzer.h declares it extern).

#include <cstdio>
#include <string>
#include <vector>

#include "MotecSetupAnalyzer.h"
#include "ReportLabels.h"
#include "RuleConfig.h"

Thresholds g_thresholds;

static int g_pass = 0;
static int g_fail = 0;

static void check(bool ok, const std::string& what) {
    if (ok) { ++g_pass; return; }
    ++g_fail;
    std::printf("  FAIL: %s\n", what.c_str());
}

using reportlabels::humanizeCauseId;
using reportlabels::causeLabel;
using reportlabels::adjustmentLabel;
using reportlabels::symptomLabel;
using reportlabels::frenchCauseLabel;
using reportlabels::frenchAdjustmentLabel;
using reportlabels::frenchSymptomLabel;

// ---------------------------------------------------------------------------
// A. humanizeCauseId
// ---------------------------------------------------------------------------
static void testHumanize() {
    std::printf("A. humanizeCauseId\n");
    // The function capitalises the first letter of every word, so the output is
    // Title Case, not sentence case.
    check(humanizeCauseId("rear_rebound_too_high") == "Rear Rebound Too High",
          "humanize rear_rebound_too_high");
    check(humanizeCauseId("") == "", "humanize empty string");
    check(humanizeCauseId("a") == "A", "humanize single char");
    check(humanizeCauseId("__") == "", "humanize only separators");
    check(humanizeCauseId("damper") == "Damper", "humanize single word");
    check(humanizeCauseId("already_Capital") == "Already Capital",
          "humanize leaves an existing capital alone");
}

// ---------------------------------------------------------------------------
// B. Fallback for ids the catalog does not know (rules.json additions)
// ---------------------------------------------------------------------------
static void testFallback() {
    std::printf("B. unknown-id fallback\n");
    check(causeLabel("brand_new_cause", true) == "Brand New Cause",
          "unknown cause falls back to humanised id in FR");
    check(adjustmentLabel("brand_new_knob", true) == "Brand New Knob",
          "unknown adjustment falls back in FR");
    check(symptomLabel("brand_new_symptom", true) == "Brand New Symptom",
          "unknown symptom falls back in FR");
    check(causeLabel("rear_rebound_too_high", false) == "Rear Rebound Too High",
          "English never uses the French table");
    check(causeLabel("rear_rebound_too_high", true) != "Rear Rebound Too High",
          "French uses the French table");
    check(frenchCauseLabel("rear_rebound_too_high") != 0, "known cause has FR label");
    check(frenchCauseLabel("nope") == 0, "unknown cause has no FR label");
    check(frenchAdjustmentLabel("reduce_rear_rebound") != 0,
          "known adjustment has FR label");
    check(frenchAdjustmentLabel("nope") == 0, "unknown adjustment has no FR label");
}

// ---------------------------------------------------------------------------
// C. The live catalog must be fully covered by the French tables
// ---------------------------------------------------------------------------
static void testCatalogCoverage() {
    std::printf("C. catalog coverage\n");
    RuleConfig::instance().resetToDefaults();
    const std::vector<RuleSymptom>& rules = RuleConfig::instance().rules();

    check(!rules.empty(), "catalog is not empty");

    int symptomCount = 0, causeCount = 0;
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const RuleSymptom& s = rules[i];
        ++symptomCount;
        if (!frenchSymptomLabel(s.id))
            check(false, "symptom without FR label: " + s.id);

        for (std::size_t j = 0; j < s.causes.size(); ++j) {
            const CauseEntry& c = s.causes[j];
            ++causeCount;
            if (!frenchCauseLabel(c.cause))
                check(false, "cause without FR label: " + c.cause);
            if (!frenchAdjustmentLabel(c.adjustment))
                check(false, "adjustment without FR label: " + c.adjustment);
        }
    }
    std::printf("  catalog: %d symptoms, %d causes\n", symptomCount, causeCount);
    check(symptomCount >= 10, "at least the 10 built-in symptoms are present");
    check(causeCount >= 30, "at least the 30 built-in causes are present");
}

// ---------------------------------------------------------------------------
// D. Alias-name table lines up with the enum
// ---------------------------------------------------------------------------
static void testAliasNames() {
    std::printf("D. alias names\n");
    int count = 0;
    const AnalysisAliasName* table = analysisAliasNames(count);
    check(count == static_cast<int>(AnalysisAlias::TyreAvgTempRR) + 1,
          "alias name table length matches the last enumerator");

    // Every enumerator must have a non-empty EN and FR name, and the table must
    // be in enum order (row i names enumerator i).
    bool allNamed = true;
    for (int i = 0; i < count; ++i) {
        const AnalysisAliasName& e = table[i];
        if (static_cast<int>(e.alias) != i) {
            check(false, "alias table out of enum order at row " + std::to_string(i));
            allNamed = false;
            break;
        }
        if (!e.en || !e.en[0] || !e.fr || !e.fr[0]) {
            check(false, "alias row " + std::to_string(i) + " has an empty name");
            allNamed = false;
        }
    }
    check(allNamed, "every enumerator has an EN and FR name");

    // Spot-check a few names so a mis-ordered table cannot pass by luck.
    check(analysisAliasName(AnalysisAlias::WaterTemp, ReportLanguage::English)
              == "Water temperature", "WaterTemp EN name");
    check(analysisAliasName(AnalysisAlias::SteerAngleAvg, ReportLanguage::English)
              == "Steering angle (mean)", "SteerAngleAvg EN name");
    check(analysisAliasName(AnalysisAlias::TyrePressFL, ReportLanguage::French)
              == "Pression pneu FL", "TyrePressFL FR name");

    // The FR column must differ from EN somewhere, otherwise localisation is a no-op.
    bool anyDiffers = false;
    for (int i = 0; i < count; ++i)
        if (std::string(table[i].en) != std::string(table[i].fr)) { anyDiffers = true; break; }
    check(anyDiffers, "FR alias names are not a copy of the EN names");

    // Out-of-range ordinals must not read past the table.
    check(analysisAliasName(static_cast<AnalysisAlias>(9999), ReportLanguage::English)
              == "alias#9999", "out-of-range alias renders as alias#<n>");
}

int main() {
    std::printf("== report labels (P2-6) ==\n");
    testHumanize();
    testFallback();
    testCatalogCoverage();
    testAliasNames();
    std::printf("\n%d/%d checks passed\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
