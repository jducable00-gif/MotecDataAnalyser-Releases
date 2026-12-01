// =============================================================================
//  test_mapping_sink_parity.cpp - P1-5 guard.
//
//  Do NOT rename this harness to contain "dispatch": the COFF linker's UAC heuristic
//  treats the substring "patch" as an installer name and embeds
//  requestedExecutionLevel=highestAvailable, so the exe fails to launch unelevated.
//
//  mapping.json is the contract between the live captures and LapStats. When a
//  LIVE row names an alias that the dispatch table in LiveChannelResolver.cpp
//  does not know, build() silently produces a null sink: the channel is read
//  from the sim, converted, and thrown away, and validate() used to dump every
//  such name into the summary memo (hundreds of them).
//
//  This harness pins the three halves of the fix:
//    A. Parity: for every profile, build() reports NO missing sink. A row that
//       documents a channel we deliberately do not consume must say so with
//       "feed":false, which is the only way to be silent.
//    B. The feed flag parses, and a feed:false row still resolves (it is read
//       and exported to the .ld) while being excluded from missingAliases.
//    C. validate() caps the informational list, so a stale mapping.json can
//       never flood the UI.
//    D. The Tyre_Temp_Avg_* aliases (AMS2 + R3E) really do reach LapStats.
//
//  Pure ASCII on purpose (bcc32c encodes narrow literals as CP1252).
//  This harness owns g_thresholds (analyze_motec_setup.cpp is not linked).
// =============================================================================

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "MotecSetupAnalyzer.h"
#include "RuleConfig.h"
#include "LiveChannelResolver.h"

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

static const char* kMappingPath = "..\\MotecDataAnalyser.mapping.json";

struct ProfileCase {
    const char* name;
    ChannelProfile profile;
};

// Counts mapping.json rows for a profile that ask to be fed (source LIVE, feed != false).
static int countFeedableLiveRows(ChannelProfile p) {
    const std::vector<ChannelMapping>& all = RuleConfig::instance().channelMappings();
    int n = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const ChannelMapping& cm = all[i];
        if (cm.type != ChannelMappingType::Raw) continue;
        if (cm.source != MappingSource::LiveSharedMemory) continue;
        if (cm.profile != p && cm.profile != ChannelProfile::Generic) continue;
        if (!cm.feed) continue;
        ++n;
    }
    return n;
}

static bool hasAliasWithFeed(const std::vector<ChannelMapping>& all,
                             const std::string& alias,
                             ChannelProfile profile,
                             MappingSource source,
                             bool feed) {
    for (std::size_t i = 0; i < all.size(); ++i) {
        const ChannelMapping& cm = all[i];
        if (cm.alias == alias && cm.profile == profile &&
            cm.source == source && cm.feed == feed)
            return true;
    }
    return false;
}

int main() {
    using LiveChannel::ResolvedChannelTable;

    std::printf("mapping_sink_parity: start\n");
    std::fflush(stdout);

    // ---------------------------------------------------------------------
    // 0. mapping.json must load at all. If this fails everything below is
    //    vacuous (an empty mapping vector makes every parity check pass).
    // ---------------------------------------------------------------------
    RuleLoadStatus st = RuleConfig::instance().loadChannelMappings(kMappingPath);
    CHECK(st == RuleLoadStatus::Ok);
    const std::vector<ChannelMapping>& all = RuleConfig::instance().channelMappings();
    if (all.empty()) {
        std::printf("FAIL mapping.json produced no channel mappings (%s)\n", kMappingPath);
        return 1;
    }
    std::printf("mapping.json loaded: %d rows\n", static_cast<int>(all.size()));

    // ---------------------------------------------------------------------
    // A. Parity: no profile may end up with a LIVE alias that wants feeding
    //    but has no dispatch sink.
    // ---------------------------------------------------------------------
    ProfileCase cases[] = {
        { "EVOM1", ChannelProfile::EvoM1 },
        { "AMS2",  ChannelProfile::AMS2  },
        { "PMR",   ChannelProfile::Pmr   },
        { "R3E",   ChannelProfile::R3e   },
    };
    for (std::size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c) {
        ResolvedChannelTable table;
        table.build(cases[c].profile);
        const int feedable = countFeedableLiveRows(cases[c].profile);
        std::printf("%-6s rows=%4d  resolved=%4zu  missing-sink=%4zu\n",
                    cases[c].name, feedable, table.channels.size(), table.missingAliases.size());
        // A non-empty table proves the profile's rows were parsed at all.
        CHECK(!table.channels.empty());
        if (!table.missingAliases.empty()) {
            for (std::size_t k = 0; k < table.missingAliases.size() && k < 10; ++k)
                std::printf("  %s: no sink for '%s'\n", cases[c].name, table.missingAliases[k].c_str());
        }
        CHECK(table.missingAliases.empty());
    }

    // ---------------------------------------------------------------------
    // B. The "feed" flag round-trips: a feed:false row is still resolved into
    //    the table (so it is exported to the .ld) but is not reported.
    // ---------------------------------------------------------------------
    {
        const bool anyCatalogOnly = hasAliasWithFeed(all, "Tyre_Rim_Temp_FL", ChannelProfile::AMS2,
                                                     MappingSource::LiveSharedMemory, false);
        CHECK(anyCatalogOnly);   // mapping.json must still carry catalog-only rows

        ResolvedChannelTable table;
        table.build(ChannelProfile::AMS2);
        int rimRows = 0;
        for (std::size_t i = 0; i < table.channels.size(); ++i)
            if (table.channels[i].alias == "Tyre_Rim_Temp_FL") ++rimRows;
        CHECK(rimRows == 1);     // kept in the table despite feed:false
    }

    // ---------------------------------------------------------------------
    // C. validate() caps the informational list. Simulate a stale mapping by
    //    hand: 25 missing aliases must collapse to 20 names + a "... and N more".
    // ---------------------------------------------------------------------
    {
        ResolvedChannelTable table;
        table.build(ChannelProfile::AMS2);
        CHECK(!table.channels.empty());
        for (int i = 0; i < 25; ++i) {
            char name[32];
            std::sprintf(name, "Fake_Alias_%02d", i);
            table.missingAliases.push_back(name);
        }
        std::string report;
        const bool ok = table.validate(std::vector<std::string>(), report);
        CHECK(ok);   // informational only, never fatal
        int commas = 0;
        for (std::size_t i = 0; i < report.size(); ++i) if (report[i] == ',') ++commas;
        std::printf("validate() report: %d bytes, %d separators\n",
                    static_cast<int>(report.size()), commas);
        CHECK(report.find("Fake_Alias_19") != std::string::npos);
        CHECK(report.find("Fake_Alias_20") == std::string::npos);
        CHECK(report.find("and 5 more") != std::string::npos);
        CHECK(report.size() < 1200);
    }

    // ---------------------------------------------------------------------
    // D. Tyre_Temp_Avg_* is a real feed, not just a silenced warning: the AMS2
    //    and R3E rows must land in LapStats::tyreAvgTemp*.
    // ---------------------------------------------------------------------
    {
        const bool ams2Live = hasAliasWithFeed(all, "Tyre_Temp_Avg_FL", ChannelProfile::AMS2,
                                               MappingSource::LiveSharedMemory, true);
        const bool r3eLive  = hasAliasWithFeed(all, "Tyre_Temp_Avg_FL", ChannelProfile::R3e,
                                               MappingSource::LiveSharedMemory, true);
        CHECK(ams2Live);
        CHECK(r3eLive);

        ResolvedChannelTable table;
        table.build(ChannelProfile::AMS2);
        LapStats lap;
        std::unordered_map<std::string, double> raw;
        raw["mTyreTemp[0]"] = 80.0;
        raw["mTyreTemp[1]"] = 82.0;
        raw["mTyreTemp[2]"] = 84.0;
        raw["mTyreTemp[3]"] = 86.0;
        LiveChannel::FeedLapFromTable(lap, raw, table, 0.0);
        CHECK(lap.tyreAvgTempLF.count == 1);
        CHECK(std::fabs(lap.tyreAvgTempLF.average() - 80.0) < 1e-9);
        CHECK(std::fabs(lap.tyreAvgTempRR.average() - 86.0) < 1e-9);
        // The shoulder channels must NOT be fed by the average rows.
        CHECK(lap.tyreInnerTempLF.count == 0);
        CHECK(lap.tyreCentreTempLF.count == 0);
    }

    // ---------------------------------------------------------------------
    // E. RaceRoom's tyre, brake, pressure, and engine-temperature values must
    //    reach the same normalized LapStats sinks through the JSON table.
    // ---------------------------------------------------------------------
    {
        ResolvedChannelTable table;
        table.build(ChannelProfile::R3e);

        LapStats lap;
        std::unordered_map<std::string, double> raw;
        for (int i = 0; i < 4; ++i) {
            raw["tire_pressure[" + std::to_string(i) + "]"] = 200.0 + i;
            raw["brake_temp[" + std::to_string(i) + "]"] = 300.0 + i;
            raw["tireAvgTemp[" + std::to_string(i) + "]"] = 80.0 + i;
            for (int pos = 0; pos < 3; ++pos)
                raw["tireTemp" + std::to_string(i * 3 + pos)] = 70.0 + i * 3 + pos;
        }
        raw["engine_temp"] = 95.0;
        raw["engine_oil_temp"] = 110.0;

        LiveChannel::FeedLapFromTable(lap, raw, table, 0.0);

        StatSummary* pressure[4] = { &lap.pressureLF, &lap.pressureRF, &lap.pressureLR, &lap.pressureRR };
        StatSummary* brake[4] = { &lap.brakeTempLF, &lap.brakeTempRF, &lap.brakeTempLR, &lap.brakeTempRR };
        StatSummary* avgTyre[4] = {
            &lap.tyreAvgTempLF, &lap.tyreAvgTempRF, &lap.tyreAvgTempLR, &lap.tyreAvgTempRR
        };
        StatSummary* inner[4] = {
            &lap.tyreInnerTempLF, &lap.tyreInnerTempRF, &lap.tyreInnerTempLR, &lap.tyreInnerTempRR
        };
        StatSummary* middle[4] = {
            &lap.tyreCentreTempLF, &lap.tyreCentreTempRF, &lap.tyreCentreTempLR, &lap.tyreCentreTempRR
        };
        StatSummary* outer[4] = {
            &lap.tyreOuterTempLF, &lap.tyreOuterTempRF, &lap.tyreOuterTempLR, &lap.tyreOuterTempRR
        };
        for (int i = 0; i < 4; ++i) {
            CHECK(pressure[i]->count == 1);
            CHECK(std::fabs(pressure[i]->average() - (200.0 + i) * 0.1450377) < 1e-9);
            CHECK(brake[i]->count == 1);
            CHECK(std::fabs(brake[i]->average() - (300.0 + i)) < 1e-9);
            CHECK(avgTyre[i]->count == 1);
            CHECK(std::fabs(avgTyre[i]->average() - (80.0 + i)) < 1e-9);
            CHECK(inner[i]->count == 1);
            CHECK(std::fabs(inner[i]->average() - (70.0 + i * 3)) < 1e-9);
            CHECK(middle[i]->count == 1);
            CHECK(std::fabs(middle[i]->average() - (71.0 + i * 3)) < 1e-9);
            CHECK(outer[i]->count == 1);
            CHECK(std::fabs(outer[i]->average() - (72.0 + i * 3)) < 1e-9);
        }
        CHECK(lap.waterTemp.count == 1);
        CHECK(std::fabs(lap.waterTemp.average() - 95.0) < 1e-9);
        CHECK(lap.oilTemp.count == 1);
        CHECK(std::fabs(lap.oilTemp.average() - 110.0) < 1e-9);
    }

    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
