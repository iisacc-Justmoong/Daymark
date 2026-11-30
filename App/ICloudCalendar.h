#pragma once
#include <iiCalendarIntegration/ExternalCalendar.h>
#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace daymark {
// An authenticated, bounded WebDAV operation. The caller owns both the request
// and credentials; adapters must use HTTPS and must never log their contents.
struct ICloudRequest final {
    std::string url, method, body;
    std::map<std::string, std::string> headers;
};
struct ICloudResponse final {
    int status = 0;
    std::string body, location;
};
using ICloudTransport = std::function<ICloudResponse(const ICloudRequest&, std::string_view, std::string_view)>;

// Worker-only CalDAV provider. Credentials live only for the provider's
// lifetime and are never included in public account or calendar identifiers.
class ICloudCalendarProvider final : public iiCalendarIntegration::ExternalCalendarProvider {
public:
    ICloudCalendarProvider(std::string account, std::string password, ICloudTransport transport, std::string displayZone = "UTC");
    // Verify the authenticated principal before publishing or restoring a session.
    [[nodiscard]] std::string principal();
    std::string id() const override;
    std::vector<iiCalendarIntegration::RemoteCalendar> calendars() override;
    std::vector<iiCalendarIntegration::Event> events(const iiCalendarIntegration::RemoteCalendar&, iiCalendarIntegration::TimeRange) override;
private:
    std::string account_, password_, principal_, home_, displayZone_;
    ICloudTransport transport_;
    // Follow only bounded, validated iCloud HTTPS redirects without exposing
    // credentials to a URL, log, non-iCloud origin, or cleartext connection.
    ICloudResponse request(ICloudRequest request);
    void discover();
};
// Production adapter uses a fresh TLS-verified handle for each request.
[[nodiscard]] ICloudTransport iCloudHttpsTransport();
} // namespace daymark
