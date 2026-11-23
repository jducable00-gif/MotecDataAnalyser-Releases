//---------------------------------------------------------------------------
// test_tablet_server.cpp — Gate C functional verification harness.
// Starts TabletReportServer on a test port, verifies:
//   1) GET / returns HTML with expected markers (section cards, tyre grid, etc.)
//   2) GET /api/report initially returns the empty document JSON
//   3) After setPayload(), GET /api/report returns exact payload
//   4) stop() is idempotent and clean
//   5) P1-6: both routes answer 401 without the session token, 200 with it, and
//      a non-loopback bind is refused unless the LAN opt-in is set.
//---------------------------------------------------------------------------

#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32")

#include "../HttpServer.h"
#include <cstdio>
#include <cstring>
#include <string>

// Stubs to satisfy cp32mt.lib's VCL-aware CRT wrapper in a console app.
extern "C" {
void __InitVCL();
void __ExitVCL() {}
}

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL: %s\n", msg); ++g_failures; } \
    else         { printf("PASS: %s\n", msg); } \
} while(0)

// Simple HTTP GET helper — connects to 127.0.0.1:<port>, sends request, reads full response.
// `token` is sent as both a query parameter and the X-Report-Token header when non-null.
static std::string httpGet(const char* path, int port, const char* token = nullptr) {
    WSADATA wsa; WSAStartup(MAKEWORD(2,2), &wsa);
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return "";

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons((u_short)port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (connect(s, (sockaddr*)&addr, sizeof(addr)) != 0) { closesocket(s); WSACleanup(); return ""; }

    std::string req = std::string("GET ") + path;
    if (token && *token)
        req += std::string(std::string(path).find('?') == std::string::npos ? "?" : "&") + "token=" + token;
    req += " HTTP/1.1\r\nHost: localhost\r\n";
    if (token && *token)
        req += std::string("X-Report-Token: ") + token + "\r\n";
    req += "Connection: close\r\n\r\n";
    send(s, req.c_str(), (int)req.size(), 0);

    // Read until connection closes (server sends Connection:close).
    std::string resp;
    char buf[4096];
    int n;
    while ((n = recv(s, buf, sizeof(buf), 0)) > 0) {
        resp.append(buf, n);
    }
    closesocket(s);
    WSACleanup();
    return resp;
}

// Status code from a raw response ("HTTP/1.1 401 Unauthorized" -> 401). 0 if absent.
static int httpStatus(const std::string& raw) {
    if (raw.compare(0, 5, "HTTP/") != 0) return 0;
    size_t sp = raw.find(' ');
    if (sp == std::string::npos) return 0;
    return atoi(raw.c_str() + sp + 1);
}

// Extract body after "\r\n\r\n" from an HTTP response.
static std::string httpBody(const std::string& raw) {
    size_t pos = raw.find("\r\n\r\n");
    if (pos == std::string::npos) return "";
    return raw.substr(pos + 4);
}

// Check that a string contains all given substrings.
static bool containsAll(const std::string& haystack, const char* const* needles, int count) {
    for (int i = 0; i < count; ++i)
        if (haystack.find(needles[i]) == std::string::npos) return false;
    return true;
}

int main() {
    printf("=== Gate C: TabletReportServer functional test ===\n\n");

    const int PORT = 18765; // unlikely to clash with anything real.
    const char* TOKEN = "0123456789abcdef0123456789abcdef";   // P1-6: per-session secret

    // --- Start server (no payload set yet) ---
    TabletReportServer srv(PORT);
        srv.setToken(TOKEN);
    bool started = srv.start();
    CHECK(started, "server start() returns true on test port");
    if (!started) { printf("Cannot continue without a running server.\n"); return 1; }

    // Small delay to let the accept loop thread spin up.
    Sleep(200);

        // --- Test 0 (P1-6): no token -> 401 on both routes ---
    std::string resp = httpGet("/api/report", PORT);
        CHECK(httpStatus(resp) == 401, "GET /api/report without a token returns 401");
        resp = httpGet("/", PORT);
        CHECK(httpStatus(resp) == 401, "GET / without a token returns 401");
        resp = httpGet("/api/report?token=deadbeefdeadbeefdeadbeefdeadbeef", PORT);
        CHECK(httpStatus(resp) == 401, "GET /api/report with a wrong token returns 401");
        resp = httpGet("/api/report", PORT, TOKEN);
        CHECK(httpStatus(resp) == 200, "GET /api/report with the token returns 200");

        // --- Test 1: GET /api/report with no payload → empty document JSON ---
        resp = httpGet("/api/report", PORT, TOKEN);
    CHECK(!resp.empty(), "GET /api/report returns a response");
    std::string body = httpBody(resp);
    const char* expectedEmpty[] = { "\"version\":0", "\"hasData\":false", "\"sections\":{}" };
    CHECK(containsAll(body, expectedEmpty, 3), "empty document has version:0, hasData:false, sections:{}");

    // --- Test 2: GET / returns HTML with key structural markers ---
        resp = httpGet("/", PORT, TOKEN);
    CHECK(!resp.empty(), "GET / returns a response");
    body = httpBody(resp);
    const char* htmlMarkers[] = {
        "<!DOCTYPE html>",
        "tyreGrid",          // tyre heat map container
        "brakeWrap",         // brake bars container
        "damperGrid",        // damper histograms container
        "sectionsWrap",      // section cards container
        "/api/report",       // poll endpoint in JS
        "lastVersion"        // version tracking variable
    };
    CHECK(containsAll(body, htmlMarkers, 7), "HTML contains all key structural markers");

    // --- Test 3: setPayload then GET /api/report returns exact payload ---
    const char* testJson = "{\"version\":42,\"meta\":{\"carName\":\"Test Car\",\"trackName\":\"Circuit X\","
                           "\"lapCountIncluded\":5,\"hasData\":true},"
                           "\"sections\":{\"Summary\":{\"content\":\"All good.\",\"hasRecommendation\":false}},"
                           "\"lapStats\":{\"tyreTempsAvg\":[82.1,83.0,84.5,81.9,82.7,83.8,80.5,81.2,82.0,79.8,80.6,81.4],"
                           "\"brakeTempAvg\":[350.0,345.0,340.0,338.0],\"brakeTempMax\":[420.0,415.0,410.0,405.0]}}";
    srv.setPayload(testJson);

    resp = httpGet("/api/report", PORT, TOKEN);
    body = httpBody(resp);
    CHECK(body.find("\"version\":42") != std::string::npos, "payload version 42 present after setPayload");
    CHECK(body.find("Test Car") != std::string::npos, "carName 'Test Car' in payload response");
    CHECK(body.find("tyreTempsAvg") != std::string::npos, "tyreTempsAvg key in payload response");

    // --- Test 3b (P1-6): default bind is loopback, and a remote bind needs the opt-in ---
    TabletReportServer anySrv(PORT + 1);
    anySrv.setToken(TOKEN);
    anySrv.setBindAddress("0.0.0.0");
    CHECK(!anySrv.start(), "start() refuses INADDR_ANY without the LAN opt-in");
    CHECK(!anySrv.lastError().empty(), "refused bind reports a reason via lastError()");
    anySrv.setAllowRemoteBind(true);
    bool anyStarted = anySrv.start();
    CHECK(anyStarted, "start() accepts INADDR_ANY once the LAN opt-in is set");
    if (anyStarted) anySrv.stop();

    TabletReportServer badSrv(PORT + 2);
    badSrv.setToken(TOKEN);
    badSrv.setBindAddress("not-an-ip");
    CHECK(!badSrv.start(), "start() refuses a malformed bind address");

    TabletReportServer noTok(PORT + 3);
    noTok.start();   // no token configured at all
    CHECK(noTok.isRunning(), "server runs with no token configured");
    Sleep(100);
    CHECK(httpStatus(httpGet("/api/report", PORT + 3)) == 401,
          "a server with no token configured answers 401 (fails closed)");
    CHECK(httpStatus(httpGet("/", PORT + 3)) == 401,
          "a server with no token configured never serves the page either");
    noTok.stop();

    // --- Test 4: stop() is idempotent (call twice) and clean ---
    srv.stop();
    printf("PASS: first stop() completed without hang\n");
    bool runningAfterStop = srv.isRunning();
    CHECK(!runningAfterStop, "isRunning()==false after stop()");

    // Second stop should be a safe no-op.
    srv.stop();
    printf("PASS: second stop() (idempotent) completed cleanly\n");

    // --- Test 5: restart works (start/stop cycle) ---
    bool restarted = srv.start();
    CHECK(restarted, "server can start again after stop (restart cycle)");
    if (restarted) {
        Sleep(100);
        CHECK(httpStatus(httpGet("/api/report", PORT)) == 401,
              "token still required after a restart");
        resp = httpGet("/api/report", PORT, TOKEN);
        body = httpBody(resp);
        // After restart the payload is preserved in memory.
        CHECK(body.find("\"version\":42") != std::string::npos, "payload survives stop/start cycle");
        srv.stop();
    }

    printf("\n=== Result: %d failure(s) ===\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}
