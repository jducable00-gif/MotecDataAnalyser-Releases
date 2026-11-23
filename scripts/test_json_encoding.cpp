// =============================================================================
//  test_json_encoding.cpp - P2-6 harness.
//
//  The tablet payload has two legitimate producers with *different* encodings:
//    * report text built from narrow literals -> bcc32c emits CP1252 bytes
//    * live car/track names from simulator shared memory / UDP -> UTF-8 bytes
//  reportjson::jsonEscape() used to run every string through the CP1252->UTF-8
//  converter unconditionally, which double-encoded the UTF-8 ones
//  ("E2 86 92" -> "C3 A2 C2 80 C2 92") and the tablet showed mojibake.
//  jsonEscape() now sniffs with looksLikeUtf8() first.
//
//  Pure ASCII on purpose (bcc32c encodes narrow literals as CP1252); every
//  non-ASCII byte below is written as an explicit \x escape.
//  This harness owns g_thresholds (analyze_motec_setup.cpp is not linked).
//  Exit code: 0 = all checks passed; 1 = at least one failure.
// =============================================================================

#include <cstdio>
#include <string>

#include "ReportJsonWriter.h"

Thresholds g_thresholds = Thresholds();

static int g_checks = 0;
static int g_failures = 0;

static void section(const char* name) {
    std::printf("\n--- %s ---\n", name);
    std::fflush(stdout);
}

// Renders bytes as "\xE2\x86\x92" so failures are readable in a cp1252 console.
static std::string hex(const std::string& s) {
    static const char* kDigits = "0123456789ABCDEF";
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 0x20 && c < 0x7F && c != '\\') { out += static_cast<char>(c); }
        else {
            out += "\\x";
            out += kDigits[(c >> 4) & 0xF];
            out += kDigits[c & 0xF];
        }
    }
    return out;
}

static void checkEq(const char* what, const std::string& got,
                    const std::string& expected, int line) {
    ++g_checks;
    if (got == expected) {
        std::printf("  PASS  %s = %s\n", what, hex(got).c_str());
    } else {
        ++g_failures;
        std::printf("  FAIL  %s\n        got      %s\n        expected %s   (line %d)\n",
                    what, hex(got).c_str(), hex(expected).c_str(), line);
    }
}
#define CHECK_EQ(what, got, expected) checkEq((what), (got), (expected), __LINE__)

static void checkUtf8(const char* what, const std::string& in, bool expected, int line) {
    ++g_checks;
    const bool got = reportjson::looksLikeUtf8(in);
    if (got == expected) {
        std::printf("  PASS  looksLikeUtf8(%s) = %s\n", hex(in).c_str(),
                    got ? "true" : "false");
    } else {
        ++g_failures;
        std::printf("  FAIL  looksLikeUtf8(%s) = %s (expected %s)   (line %d)\n",
                    hex(in).c_str(), got ? "true" : "false",
                    expected ? "true" : "false", line);
    }
}
#define CHECK_UTF8(what, in, expected) checkUtf8((what), (in), (expected), __LINE__)

int main() {
    std::printf("== reportjson UTF-8 sniffing / CP1252 conversion ==\n");

    section("A. looksLikeUtf8 accepts real UTF-8 and ASCII");
    CHECK_UTF8("empty",       "", true);
    CHECK_UTF8("ascii",       "Silverstone GP", true);
    CHECK_UTF8("2-byte",      "\xC3\xA9", true);              // e-acute
    CHECK_UTF8("3-byte en-dash", "\xE2\x80\x93", true);
    CHECK_UTF8("3-byte arrow",   "\xE2\x86\x92", true);        // R3E track names
    CHECK_UTF8("4-byte",      "\xF0\x9F\x8F\x8C", true);       // race car emoji
    CHECK_UTF8("mixed ascii", "Bathurst Mount Panorama \xE2\x80\x93", true);

    section("B. looksLikeUtf8 rejects CP1252 and malformed sequences");
    CHECK_UTF8("cp1252 e-acute", "\xE9", false);               // single high byte
    CHECK_UTF8("cp1252 degree",  "\xB0", false);
    CHECK_UTF8("cp1252 em-dash", "\x97", false);
    CHECK_UTF8("cp1252 euro",    "\x80", false);
    CHECK_UTF8("cp1252 French",  "Temp\xE9rature du moteur \xE0 118\xB0" "C", false);
    CHECK_UTF8("lone continuation", "\x80\x80", false);
    CHECK_UTF8("overlong C0 80",  "\xC0\x80", false);
    CHECK_UTF8("overlong E0 80 80", "\xE0\x80\x80", false);
    CHECK_UTF8("surrogate ED A0 80", "\xED\xA0\x80", false);
    CHECK_UTF8("out of range F5", "\xF5\x80\x80\x80", false);
    CHECK_UTF8("truncated 3-byte", "\xE2\x86", false);
    CHECK_UTF8("bad continuation", "\xE2\x41\x92", false);

    section("C. toUtf8 passes UTF-8 through byte-identical (the P2-6 bug)");
    // Regression: this used to come back as C3 A2 C2 80 C2 92.
    CHECK_EQ("arrow",   reportjson::toUtf8("\xE2\x86\x92"), "\xE2\x86\x92");
    CHECK_EQ("en-dash", reportjson::toUtf8("\xE2\x80\x93"), "\xE2\x80\x93");
    CHECK_EQ("emoji",   reportjson::toUtf8("\xF0\x9F\x8F\x8C"), "\xF0\x9F\x8F\x8C");
    CHECK_EQ("ascii",   reportjson::toUtf8("Paul Ricard"), "Paul Ricard");

    section("D. toUtf8 converts CP1252 report text");
    CHECK_EQ("e-acute",  reportjson::toUtf8("\xE9"), "\xC3\xA9");
    CHECK_EQ("degree",   reportjson::toUtf8("\xB0"), "\xC2\xB0");
    CHECK_EQ("em-dash",  reportjson::toUtf8("\x97"), "\xE2\x80\x94");
    CHECK_EQ("euro",     reportjson::toUtf8("\x80"), "\xE2\x82\xAC");
    CHECK_EQ("curly quote", reportjson::toUtf8("\x93\x94"), "\xE2\x80\x9C\xE2\x80\x9D");
    CHECK_EQ("French sentence",
             reportjson::toUtf8("Temp\xE9rature \xE0 118\xB0" "C"),
             "Temp\xC3\xA9rature \xC3\xA0 118\xC2\xB0" "C");

    section("E. jsonEscape: no double encoding, escaping still correct");
    CHECK_EQ("live UTF-8 name",
             reportjson::jsonEscape("Nordschleife \xE2\x80\x93 N24"),
             "Nordschleife \xE2\x80\x93 N24");
    CHECK_EQ("report CP1252 text",
             reportjson::jsonEscape("Surchauffe \xE0 118\xB0" "C"),
             "Surchauffe \xC3\xA0 118\xC2\xB0" "C");
    CHECK_EQ("quote + backslash",
             reportjson::jsonEscape("a\"b\\c"), "a\\\"b\\\\c");
    CHECK_EQ("control chars",
             reportjson::jsonEscape("x\ny\tz\x01"), "x\\ny\\tz\\u0001");
    // A CP1252 high byte must never be emitted raw into the payload: the result
    // has to be well-formed UTF-8.
    {
        const std::string out = reportjson::jsonEscape("degre\xB0");
        ++g_checks;
        if (reportjson::looksLikeUtf8(out))
            std::printf("  PASS  output is valid UTF-8: %s\n", hex(out).c_str());
        else { ++g_failures; std::printf("  FAIL  output not UTF-8: %s\n", hex(out).c_str()); }
    }

    std::printf("\n%s -- %d checks, %d failures\n",
                (g_failures == 0) ? "ALL CHECKS PASSED" : "CHECKS FAILED",
                g_checks, g_failures);
    std::fflush(stdout);
    return (g_failures == 0) ? 0 : 1;
}
