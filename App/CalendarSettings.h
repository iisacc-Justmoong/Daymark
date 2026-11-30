#pragma once
#include <iiSDKCore>
#include <functional>

// The host delivers a launch result on the UI thread; it does not report or
// modify the user's calendar permission. Every request is independent.
using CalendarSettingsCompletion = std::function<void(ii::core::Result<void>)>;
using CalendarSettingsRequest = std::function<void(CalendarSettingsCompletion)>;
void openNativeCalendarPrivacySettings(CalendarSettingsCompletion completion);

#ifdef __OBJC__
@class NSURL;
@class NSWorkspaceOpenConfiguration;
// The injected opener owns the OS launch. Keeping it separate lets the route
// and activation policy be checked without opening a real system application.
using CalendarSettingsURLOpener = std::function<void(NSURL*, NSWorkspaceOpenConfiguration*, CalendarSettingsCompletion)>;
void routeCalendarPrivacySettings(CalendarSettingsURLOpener opener, CalendarSettingsCompletion completion);
#endif
// Open the operating-system Reminders permission page without requesting access.
[[nodiscard]] ii::core::Result<void> openNativeRemindersPrivacySettings();
