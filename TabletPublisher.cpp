#include "TabletPublisher.h"
#include <vector>
#include <random>      // std::random_device (OS CSPRNG-backed) for the session token
#include "LapReportGenerator.h"   // LapStats, ReportResult, getValidLaps
#include "MotecSetupAnalyzer.h"    // buildAverageLapData (free function)
#include "ReportJsonWriter.h"      // reportjson::

TabletPublisher::TabletPublisher(int defaultPort) : server_(defaultPort) {}

bool TabletPublisher::isRunning() const { return server_.isRunning(); }
void TabletPublisher::stopServer() { if (server_.isRunning()) server_.stop(); }
void TabletPublisher::setPort(int port) { server_.setPort(port); }
int  TabletPublisher::activePort() const { return server_.port(); }
bool TabletPublisher::startServer() { return server_.start(); }
std::string TabletPublisher::lastError() const { return server_.lastError(); }

void TabletPublisher::setBindAddress(const std::string& address) { server_.setBindAddress(address); }
void TabletPublisher::setAllowRemoteBind(bool allow) { server_.setAllowRemoteBind(allow); }
std::string TabletPublisher::token() const { return token_; }

void TabletPublisher::setToken(const std::string& token)
{
    token_ = token;
    server_.setToken(token);
}

// 32 hex chars from std::random_device, which the RTL backs with the OS CSPRNG.
// A fresh value per app session is enough: the token's job is to stop a stranger
// on the LAN from reading the report, not to survive a local attacker who can
// already read the process memory.
std::string TabletPublisher::generateToken()
{
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(32);
    try {
        std::random_device rd;
        for (int i = 0; i < 16; ++i) {
            const unsigned int b = rd();
            out += kHex[(b >> 4) & 0xF];
            out += kHex[b & 0xF];
        }
    } catch (...) {
        return std::string();   // caller must fail closed
    }
    return out;
}

// Live pit-exit status frame: car/track/lap appear as soon as "Leaving Pits" is shown.
// Reuses the report version counter so polling tablets never re-render a stale payload.
void TabletPublisher::publishLiveStatus(const std::string& vehicleNameUtf8,
                                        const std::string& trackLocationUtf8, int lapCount)
{
    if (!server_.isRunning()) return;

    ++version_;
    std::string json = "{\"version\":" + std::to_string(version_) + ",\"meta\":{\"hasData\":true,\"carName\":\"" + reportjson::jsonEscape(vehicleNameUtf8) + "\",\"trackName\":\"" + reportjson::jsonEscape(trackLocationUtf8) + "\",\"lapCount\":"
        + (lapCount > 0 ? std::to_string(lapCount).c_str() : "null") + ",\"onTrack\":true},\"sections\":{},\"lapStats\":null}";
    server_.setPayload(json);
}

// Push a fresh JSON payload after every analysis. No-op when the server is not running;
// the version counter lets polling clients detect changes without re-rendering identical data.
void TabletPublisher::publishReport(const ReportResult& result, const std::vector<LapStats>& laps)
{
    if (!server_.isRunning()) return;

    LapStats avg = buildAverageLapData(laps);
    int included = (int)LapReportGenerator::getValidLaps(laps).size();
    ++version_;
    server_.setPayload(reportjson::buildReportJson(result, avg, included, version_));
}
