#pragma once
// TabletReportServer lifecycle + payload publishing, extracted from MotecSetupForm.cpp so it can be unit-tested without VCL.

#include <string>
#include "HttpServer.h"
#include "MotecSetupAnalyzer.h"   // LapStats, ReportResult (via LapReportGenerator)

class TabletPublisher {
public:
    explicit TabletPublisher(int defaultPort = 8765);

    bool isRunning() const;
    void stopServer();                 // no-op if not running
    void setPort(int port);            // applied on next start while stopped (TabletReportServer semantics)
    int activePort() const;
    bool startServer();                // TabletReportServer::start shows its own error dialog on failure
    std::string lastError() const;     // why the last startServer() failed

    // P1-6: the server binds loopback and demands a token unless the caller says
    // otherwise. The publisher owns the token because it must also be rendered
    // into the URL the user copies to the tablet.
    void setBindAddress(const std::string& address);
    void setAllowRemoteBind(bool allow);
    void setToken(const std::string& token);
    std::string token() const;

    // 32 hex chars from the OS CSPRNG. Called once, when [WebServer] Token is
    // still empty; the caller stores the result so it is reused from then on.
    static std::string generateToken();

    // Live status frame: car/track/lap meta only, no report sections.
    void publishLiveStatus(const std::string& vehicleNameUtf8,
                           const std::string& trackLocationUtf8, int lapCount);

    // Full averaged-lap report payload (version embedded in the JSON).
    void publishReport(const ReportResult& result, const std::vector<LapStats>& laps);

private:
    TabletReportServer server_;
    int version_ = 1;                  // incremented per publish, sent as "version" so tablets can ignore stale frames
    std::string token_;                // mirror of server_'s token (server_ only accepts writes while stopped)
};
