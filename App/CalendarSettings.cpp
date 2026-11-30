#include "CalendarSettings.h"

// Platforms without this device-calendar permission do not expose the action.
void openNativeCalendarPrivacySettings(CalendarSettingsCompletion completion) {
    if (completion) completion(ii::core::fail(ii::core::ErrorCode::failed, "Calendar privacy settings are unavailable"));
}
ii::core::Result<void> openNativeRemindersPrivacySettings() {
    return ii::core::fail(ii::core::ErrorCode::failed, "Reminders privacy settings are unavailable");
}
