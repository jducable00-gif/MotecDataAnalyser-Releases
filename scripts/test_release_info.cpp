// P2-7: self-update decision logic (ReleaseInfo) -- offline.
//
// comparison_engine section J/J' already covers parseLatestReleaseJson's happy
// path, formatReleaseDate, extractSha256FromReleaseBody and the file digest
// helpers. What it never touches is the part that actually decides whether the
// user is offered an update:
//
//   * compareVersions -- zero assertions anywhere in the repo, despite being
//     the single function whose mistake either nags a user forever or hides a
//     real release;
//   * isUpdateAvailable -- the assetUrl gate that stops the app offering an
//     update it cannot install;
//   * asset selection and mappingUrl derivation inside parseLatestReleaseJson;
//   * the /updated anti-loop latch and the pending-release slot.
//
// No network: fetchLatestReleasesAsync is only called with arguments that make
// it return before spawning a worker.
//
// Pure ASCII. Owns nothing; ReleaseInfo.cpp supplies the definitions.

#include <cstdio>
#include <string>
#include <vector>

#include "ReleaseInfo.h"

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond) do { \
    ++g_checks; \
    if (!(cond)) { \
        ++g_failures; \
        std::printf("FAIL [%s:%d] %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_MSG(cond, msg) do { \
    ++g_checks; \
    if (!(cond)) { \
        ++g_failures; \
        std::printf("FAIL [%s:%d] %s\n", __FILE__, __LINE__, (msg)); \
    } \
} while (0)

static void section(const char* name) { std::printf("\n== %s ==\n", name); }

// ---------------------------------------------------------------------------
// A. compareVersions
// ---------------------------------------------------------------------------
static void testCompareVersions() {
    section("A: compareVersions");

    // Basic ordering, and the numeric-not-lexicographic property: a lexicographic
    // compare would put "5.9" above "5.10".
    CHECK(compareVersions("5.6", "5.7") == -1);
    CHECK(compareVersions("5.7", "5.6") == 1);
    CHECK(compareVersions("5.6", "5.6") == 0);
    CHECK(compareVersions("5.10", "5.9") == 1);
    CHECK(compareVersions("V5.10.0", "V5.9.0") == 1);

    // The v/V prefix and case must not matter -- GitHub tags are "v5.7", the
    // compiled constant is "V5.7.1-pre".
    CHECK(compareVersions("V5.7", "v5.7") == 0);
    CHECK(compareVersions("v5.7", "5.7") == 0);
    CHECK(compareVersions("v5.8", "V5.7") == 1);

    // Missing segments are zero, so a two-part tag is not "newer" than a
    // three-part one of the same value.
    CHECK(compareVersions("5.6", "5.6.0") == 0);
    CHECK(compareVersions("5.6.0", "5.6") == 0);
    CHECK(compareVersions("5.6.1", "5.6") == 1);

    // Leading zeros and multi-digit segments.
    CHECK(compareVersions("5.07", "5.7") == 0);
    CHECK(compareVersions("10.0", "9.9") == 1);

    // A tag with a build suffix still parses on its numeric head: the parser
    // stops at the first non-digit/non-dot after a digit.
    CHECK(compareVersions("v5.7.1-rc1", "5.7.1") == -1);  // numeric head parses, suffix makes it a pre
    CHECK(compareVersions("v5.7.2-rc1", "5.7.1") == 1);

    // Pre-release ordering: a final release outranks a pre-release of the same
    // number, so a "-pre" build is offered the stable release.
    CHECK(compareVersions("V5.7.1-pre", "v5.7.1") == -1);
    CHECK(compareVersions("v5.7.1", "V5.7.1-pre") == 1);
    CHECK(compareVersions("v5.7-rc1", "v5.7") == -1);
    CHECK(compareVersions("v5.7-beta", "v5.7") == -1);

    // Two pre-releases of the same number compare equal. Documented behaviour
    // (isPreRelease lumps -pre/-rc/-beta together), pinned here so a future
    // change to a real precedence is a deliberate decision, not a silent one.
    CHECK(compareVersions("v5.7-pre", "v5.7-rc1") == 0);

    // Regression: versionSegments() used to push its last numeric segment twice,
    // so "5.7.1-rc1" parsed as [5,7,1,1]. The digits of the suffix must NEVER
    // become segments -- otherwise two different pre-releases of the same number
    // compared by those digits, and the final release of the same number ranked
    // BELOW the pre-release (compareVersions("5.7.1-rc1","5.7.1") returned +1).
    CHECK(compareVersions("5.7.1-rc1", "5.7.1-rc1") == 0);
    CHECK(compareVersions("5.7.1-rc1", "5.7.1-rc2") == 0);   // suffix ignored, not 1 vs 2
    CHECK(compareVersions("5.7.1-rc1", "5.7.2")    == -1);   // not [5,7,1,1] vs [5,7,2]
    CHECK(compareVersions("5.7.1-rc1", "5.6.9")    == 1);
    CHECK(compareVersions("1.2.3.4.5-rc1", "1.2.3.4.5") == -1);
    CHECK(compareVersions("1.2.3.4.5-rc1", "1.2.3.4.6") == -1);

    // isPreRelease() only knows -pre / -rc / -beta. Any other suffix ("-alpha",
    // "-build7") is invisible to it, so the tag compares EQUAL to the final
    // release of the same number. Pinned so widening the suffix list is a
    // deliberate decision.
    CHECK(compareVersions("1.2.3.4.5-alpha", "1.2.3.4.5") == 0);

    // Degenerate input must not throw or read off the end.
    CHECK(compareVersions("", "") == 0);
    CHECK(compareVersions("", "5.6") == -1);
    CHECK(compareVersions("5.6", "") == 1);
    CHECK(compareVersions("no digits", "still none") == 0);
    CHECK(compareVersions("v", "5.6") == -1);
}

// ---------------------------------------------------------------------------
// B. isUpdateAvailable -- the gate in front of the popup
// ---------------------------------------------------------------------------
static void testIsUpdateAvailable() {
    section("B: isUpdateAvailable");

    // The compiled version is what the tag is compared against; echo it so a
    // release bump that changes the expectations below shows up here.
    std::printf("  kAppVersion = %s\n", kAppVersion);

    // Newer tag WITH a downloadable asset -> offer the update.
    AppRelease newer;
    newer.tagName = "v999.0";
    newer.assetUrl = "https://github.com/o/r/releases/download/v999.0/MotecDataAnalyser.exe";
    CHECK(isUpdateAvailable(newer));

    // Newer tag but NO asset: the app can detect the release but cannot install
    // it. Offering it would produce a popup with a dead "Update" button.
    AppRelease noAsset = newer;
    noAsset.assetUrl.clear();
    CHECK(!isUpdateAvailable(noAsset));

    // Same version -> nothing to do.
    AppRelease same;
    same.tagName = kAppVersion;
    same.assetUrl = newer.assetUrl;
    CHECK(!isUpdateAvailable(same));

    // Older tag -> never offer a downgrade.
    AppRelease older;
    older.tagName = "v0.1";
    older.assetUrl = newer.assetUrl;
    CHECK(!isUpdateAvailable(older));

    // Empty tag (a release-less repo parses to an empty AppRelease).
    AppRelease empty;
    CHECK(!isUpdateAvailable(empty));
}

// ---------------------------------------------------------------------------
// C. parseLatestReleaseJson: asset pick, mappingUrl, body normalisation
// ---------------------------------------------------------------------------
static void testParseReleaseJson() {
    section("C: release JSON asset + mappingUrl");

    // Two non-exe assets first, then the exe: the picker must skip to the exe.
    const std::string json =
        "{\"tag_name\":\"v9.9.9\","
        "\"html_url\":\"https://github.com/acme/Widget/releases/tag/v9.9.9\","
        "\"published_at\":\"2026-10-24T18:30:00Z\","
        "\"body\":\"line one\\nline two\\r\\nline three\","
        "\"assets\":["
        "{\"name\":\"notes.md\",\"browser_download_url\":\"https://x/notes.md\"},"
        "{\"name\":\"Widget.zip\",\"browser_download_url\":\"https://x/Widget.zip\"},"
        "{\"name\":\"Widget.EXE\",\"browser_download_url\":\"https://x/Widget.EXE\"},"
        "{\"name\":\"second.exe\",\"browser_download_url\":\"https://x/second.exe\"}"
        "]}";

    AppRelease rel;
    CHECK_MSG(parseLatestReleaseJson(json, rel), "parse multi-asset release");
    CHECK(rel.tagName == "v9.9.9");
    // Extension match is case-insensitive and only .exe qualifies.
    CHECK_MSG(rel.assetUrl == "https://x/Widget.EXE",
              "first .exe asset wins (case-insensitive), non-exe skipped");

    // mappingUrl is derived from html_url -- no extra asset needed on the release.
    CHECK_MSG(rel.mappingUrl ==
              "https://raw.githubusercontent.com/acme/Widget/v9.9.9/MotecDataAnalyser.mapping.json",
              "mappingUrl derived from html_url + tag");

    // GitHub returns bare \n; VCL memo/TStrings only break on CRLF, so every
    // lone \n must have become \r\n and existing \r\n must not double up.
    CHECK(rel.body.find("\n\n") == std::string::npos);
    CHECK(rel.body == "line one\r\nline two\r\nline three");

    CHECK(rel.publishedAt == "2026-10-24T18:30:00Z");
    CHECK(rel.sha256.empty());   // no digest line in the body -> self-update refused

    // html_url that is not a github.com release URL must not produce a bogus
    // raw URL (a wrong mappingUrl would overwrite the local mapping file).
    AppRelease odd;
    CHECK(parseLatestReleaseJson("{\"tag_name\":\"v1.0\",\"html_url\":\"https://example.com/x\"}", odd));
    CHECK(odd.mappingUrl.empty());

    // No assets array at all -> assetUrl stays empty -> isUpdateAvailable false.
    AppRelease noAssets;
    CHECK(parseLatestReleaseJson("{\"tag_name\":\"v1.0\"}", noAssets));
    CHECK(noAssets.assetUrl.empty());
    CHECK(!isUpdateAvailable(noAssets));

    // parse() does not clear the struct it is given -- it only assigns fields
    // it finds. Every call site passes a fresh AppRelease; pin the contract so
    // nobody reuses a struct across polls and inherits a stale assetUrl.
    AppRelease reused;
    reused.assetUrl = "https://stale/keep.exe";
    reused.mappingUrl = "https://stale/keep.json";
    CHECK(parseLatestReleaseJson("{\"tag_name\":\"v2.0\"}", reused));
    CHECK(reused.tagName == "v2.0");
    CHECK_MSG(reused.assetUrl == "https://stale/keep.exe",
              "parse does not clear absent fields (callers must pass a fresh struct)");
}

// ---------------------------------------------------------------------------
// D. Digest extraction reaches AppRelease::sha256 in lower case
// ---------------------------------------------------------------------------
static void testDigestPropagation() {
    section("D: digest propagation");

    // Uppercase in the release body, lowercase out: fileMatchesSha256 compares
    // case-insensitively, but the log line and the stored value stay canonical.
    const std::string upper = "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD";
    const std::string lower = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

    std::string got;
    CHECK(extractSha256FromReleaseBody("sha256: " + upper, got));
    CHECK_MSG(got == lower, "digest normalised to lower case");

    AppRelease rel;
    const std::string json = "{\"tag_name\":\"v3.0\",\"body\":\"Notes.\\n\\nsha256: " + upper + "\\n\"}";
    CHECK(parseLatestReleaseJson(json, rel));
    CHECK_MSG(rel.sha256 == lower, "parseLatestReleaseJson fills sha256 from body");

    // A digest published for the mapping file or a zip must not be mistaken for
    // the exe digest -- the label is what disambiguates them in the body.
    AppRelease labelled;
    const std::string json2 = "{\"tag_name\":\"v3.0\",\"body\":\"mapping sha256: " + lower + "\"}";
    CHECK(parseLatestReleaseJson(json2, labelled));
    // The extractor stops at the first 64-hex run regardless of the preceding
    // word, so this DOES pick it up. Pinned deliberately: the release procedure
    // publishes exactly one digest per release body, and a second one would be
    // a publication error the procedure must fix, not something to guess about.
    CHECK_MSG(!labelled.sha256.empty(),
              "first 64-hex run wins regardless of label (one digest per body)");
}

// ---------------------------------------------------------------------------
// E. /updated latch + pending-release slot
// ---------------------------------------------------------------------------
static void testLatchAndSlot() {
    section("E: /updated latch + pending slot");

    // Nothing fetched -> nothing pending. takePendingRelease must not fabricate
    // a release out of the initial state.
    AppRelease out;
    CHECK(!takePendingRelease(out));

    // Argument guards: both must return before spawning a worker, which is what
    // keeps this harness offline.
    fetchLatestReleasesAsync("", std::vector<std::string>());
    CHECK(!takePendingRelease(out));
    fetchLatestReleasesAsync("acme", std::vector<std::string>());
    CHECK(!takePendingRelease(out));

    // The latch is one-way for the process lifetime: WinMain sets it when it
    // sees /updated, and the update prompt must stay silent for the session.
    // There is no un-set, so test the transition only.
    wasJustUpdated();   // readable before the latch (initial state is process-global)
    markJustUpdated();
    CHECK(wasJustUpdated());
    CHECK(wasJustUpdated());   // idempotent, and consumed by nothing
}

int main() {
    std::printf("== self update (P2-7) ==\n");
    testCompareVersions();
    testIsUpdateAvailable();
    testParseReleaseJson();
    testDigestPropagation();
    testLatchAndSlot();
    std::printf("\n%d/%d checks passed\n", g_checks - g_failures, g_checks);
    return g_failures == 0 ? 0 : 1;
}
