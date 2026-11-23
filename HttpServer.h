//---------------------------------------------------------------------------
// HttpServer.h — Minimal embedded HTTP server for the Tablet Report Viewer.
//
// Phase B of docs/TABLET_REPORT_VIEWER_PLAN.md: a tiny Winsock GET-only server,
// thread-per-request, that serves two endpoints on <bindAddress>:<port>:
//   GET /            -> tablet page (placeholder until Phase C swaps in real HTML)
//   GET /api/report  -> current JSON payload (always 200; starts as empty document)
//
// Design constraints:
// - No external dependencies (hand-rolled Winsock, per plan §10).
// - Port is ALWAYS a parameter — never hardcoded here.
// - Payload + version are mutex-guarded: handler threads read them while the UI
//   thread calls setPayload() after every analysis completion (§B2/B5).
// - stop() is idempotent and safe to call from any context; repeated start/stop
//   cycles must not leak sockets or hang (Gate B requirement).
// - Security (remediation P1-6): binds to 127.0.0.1 unless the caller explicitly
//   opts into LAN exposure, and both routes answer 401 unless the request carries
//   the per-session token. The server never generates the token itself — the
//   caller owns it because it also has to render it into the UI.
//---------------------------------------------------------------------------

#ifndef HTTPSERVER_H
#define HTTPSERVER_H

#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class TabletReportServer {
public:
    explicit TabletReportServer(int port);
    ~TabletReportServer();

    // Non-copyable, non-movable (owns a socket + thread).
    TabletReportServer(const TabletReportServer&) = delete;
    TabletReportServer& operator=(const TabletReportServer&) = delete;

    // Binds the listening socket and launches the accept-loop thread.
    // Returns false when the port is already in use, Winsock init fails, or the
    // bind address was refused (see setBindAddress). lastError() says which.
    bool start();

    // Human-readable reason for the most recent start() failure. Empty on success.
    const std::string& lastError() const { return lastError_; }

    // Stops accepting, closes open connections, joins all threads. Idempotent:
    // a second call (or a call before any successful start) returns immediately.
    void stop();

    bool isRunning() const { return running_.load(std::memory_order_acquire); }
    int port() const { return port_; }

    // Updates the configured port. Only meaningful while stopped (start() binds it).
    void setPort(int newPort) { if (!isRunning()) port_ = newPort; }

    // Where to bind. Defaults to loopback: a LAN-reachable report server is an
    // explicit opt-in, never a side effect of enabling the viewer. Only meaningful
    // while stopped. An empty address means INADDR_ANY and is refused unless
    // allowRemoteBind() has been set — start() then returns false rather than
    // silently opening the machine.
    void setBindAddress(const std::string& address) { if (!isRunning()) bindAddress_ = address; }
    const std::string& bindAddress() const { return bindAddress_; }

    // Per-session shared secret. Both routes answer 401 until the request carries
    // it (as ?token= or an X-Report-Token header). Empty (the default) means no
    // route is reachable at all, so forgetting to set it fails closed.
    void setToken(const std::string& token) { if (!isRunning()) token_ = token; }
    const std::string& token() const { return token_; }

    // Explicit opt-in required before a non-loopback bind address is accepted.
    void setAllowRemoteBind(bool allow) { if (!isRunning()) allowRemoteBind_ = allow; }
    bool allowRemoteBind() const { return allowRemoteBind_; }

    // Atomically replaces the served payload and bumps the monotonically
    // increasing version stamp that polling tablets compare against (§B5).
    void setPayload(const std::string& json);

private:
    static constexpr int kMaxConcurrentConnections = 8;   // plan §10 cap
    static const char* kEmptyDocumentJson;                // served before first analysis

    static void acceptLoop(TabletReportServer* self);     // runs on its own thread
    static void handleConnection(SOCKET clientSock, TabletReportServer* self);   // slot guard + exception catch-all
    static void handleConnectionInner(SOCKET clientSock, TabletReportServer* self);  // actual request handling

    int port_;
    std::string bindAddress_ = "127.0.0.1";   // loopback by default (P1-6)
    std::string token_;                       // per-session secret; empty = serve nothing
    bool allowRemoteBind_ = false;            // explicit opt-in for a non-loopback bind
    SOCKET listenSocket_ = INVALID_SOCKET;
    std::thread acceptThread_;
    std::atomic<bool> running_{false};
    bool wsaHeld_ = false;   // set in start(), cleared by the first stop() that runs — plain bool: only touched on the UI thread
    std::atomic<int> activeHandlers_{0};   // bounded to kMaxConcurrentConnections
    // One future per in-flight handler. Finished futures are pruned opportunistically
    // in the accept loop so the vector stays bounded (it does NOT grow forever).
    std::vector<std::future<void>> handlerTasks_; // track handlers for graceful join
    std::mutex threadsMutex_;                // guards handlerTasks_
    std::string lastError_;                  // set by start() on failure only (UI thread)

    mutable std::mutex payloadMutex_;      // guards payload_, version_ (read by handlers)
    std::string payload_;                  // current JSON document, empty doc at startup
    long long version_ = 1;                // bumped on every setPayload() call
};

#endif // HTTPSERVER_H
