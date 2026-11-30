#import <AppKit/AppKit.h>
#include "CalendarSettings.h"
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// Inspect the native boundary using a fake opener. No system app is launched
// and no calendar permission is requested or changed during this test.
int main() {
    @autoreleasepool {
        std::vector<CalendarSettingsCompletion> pending;
        std::vector<bool> results;
        CalendarSettingsURLOpener opener = [&](NSURL* url, NSWorkspaceOpenConfiguration* configuration,
                                                CalendarSettingsCompletion completion) {
            const std::string target = url.absoluteString.UTF8String;
            if (target != "x-apple.systempreferences:com.apple.preference.security?Privacy_Calendars" ||
                !configuration.activates || configuration.createsNewApplicationInstance)
                throw std::runtime_error("Calendar settings must reuse and activate the privacy page");
            pending.push_back(std::move(completion));
        };
        const auto completed = [&](ii::core::Result<void> result) { results.push_back(static_cast<bool>(result)); };
        routeCalendarPrivacySettings(opener, completed);
        routeCalendarPrivacySettings(opener, completed);
        if (pending.size() != 2 || !results.empty())
            throw std::runtime_error("Every settings request must reach the native opener independently");
        pending[1]({});
        pending[0](ii::core::fail(ii::core::ErrorCode::failed, "Fixture launch failed"));
        if (results != std::vector<bool>{true, false})
            throw std::runtime_error("The native route did not deliver each launch result");
    }
}
