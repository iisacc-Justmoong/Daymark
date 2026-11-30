#pragma once
#include "CalendarSession.h"
#include "CalendarSettings.h"
#include "OAuthCredentialStore.h"
#include "ICloudCalendar.h"
#include <iiSDKCore>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
class LoginViewModel;

// Device-account access is replaceable so authorization and source isolation
// can be tested without prompting the OS or reading a real calendar.
class DeviceCalendarAccess {
public:
    virtual ~DeviceCalendarAccess() = default;
    [[nodiscard]] virtual bool available() const noexcept = 0;
    [[nodiscard]] virtual iiCalendarIntegration::AppleCalendarAuthorization authorization() = 0;
    virtual void requestAccess(std::function<void(bool)> completion) = 0;
    // Reminders permission is independent of calendar event access.
    [[nodiscard]] virtual iiCalendarIntegration::AppleCalendarAuthorization remindersAuthorization() { return iiCalendarIntegration::AppleCalendarAuthorization::Denied; }
    virtual void requestRemindersAccess(std::function<void(bool)> completion) { completion(false); }
    [[nodiscard]] virtual std::vector<iiCalendarIntegration::AppleCalendarSource> sources() = 0;
    // Return calendar metadata only; events remain unread until a source is chosen.
    [[nodiscard]] virtual std::vector<iiCalendarIntegration::RemoteCalendar> sourceCalendars() = 0;
    virtual iiCalendarIntegration::CalendarAccount connect(CalendarSession& session, const std::string& sourceId,
                                                            iiCalendarIntegration::TimeRange window) = 0;
};

// The application normally uses OS services and its environment. Tests may
// supply isolated implementations without creating credentials or network I/O.
struct BrowserConnectionServices final {
    std::shared_ptr<DeviceCalendarAccess> device;
    std::function<std::string(const char*)> configuration;
    // The real host opens the system browser; tests can inspect the URL safely.
    std::function<ii::core::Result<void>(std::string_view)> openBrowser;
    // Optional fixture replacements. Production uses the native credential store.
    std::shared_ptr<daymark::OAuthCredentialStore> credentials;
    daymark::OAuthPost oauthPost;
    iiCalendarIntegration::CalendarHttpGet calendarTransport;
    // Tests and embedding hosts can explicitly disable a provider; absence of
    // an override permits a registered client to be tried without claiming verification.
    CalendarSettingsRequest openCalendarSettings;
    std::function<ii::core::Result<void>()> openRemindersSettings;
    std::optional<bool> googleDirectVerified, outlookDirectVerified;
    // Hosts may shorten the recovery poll in deterministic tests; it runs only
    // while an explicitly started device connection awaits full permission.
    std::chrono::milliseconds permissionRecheckInterval{1000};
    // Tests may replace the direct iCloud HTTPS boundary with an isolated DAV server.
    daymark::ICloudTransport iCloudTransport;
};

// Prepare the shared provider worker before the native host loop starts. The
// runtime deliberately refuses potentially blocking resizes on the UI thread.
[[nodiscard]] ii::core::Result<void> prepareCalendarWorker(ii::runtime::Application&);
// Attach the browser and device provider flows to the native view model.
void configureBrowserConnection(LoginViewModel&, ii::runtime::Application&, BrowserConnectionServices = {});
