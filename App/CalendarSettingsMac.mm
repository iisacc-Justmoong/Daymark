#import <AppKit/AppKit.h>
#include "CalendarSettings.h"
#include <utility>

// Build the same privacy route for every click. The caller supplies the OS
// opener and completion, so route construction never accesses calendar data.
void routeCalendarPrivacySettings(CalendarSettingsURLOpener opener, CalendarSettingsCompletion completion) {
    if (!completion) return;
    if (!NSThread.isMainThread) {
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(ii::core::fail(ii::core::ErrorCode::wrong_executor, "Settings require the UI thread"));
        });
        return;
    }
    NSURL* url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_Calendars"];
    NSWorkspaceOpenConfiguration* configuration = [NSWorkspaceOpenConfiguration configuration];
    if (!url || !configuration || !opener) {
        completion(ii::core::fail(ii::core::ErrorCode::failed, "Cannot prepare calendar privacy settings"));
        return;
    }
    configuration.activates = YES;
    configuration.createsNewApplicationInstance = NO;
    opener(url, configuration, std::move(completion));
}

// AppKit opens or reuses System Settings asynchronously. Its completion can
// arrive on a concurrent queue, so publish the outcome on the main UI thread.
void openNativeCalendarPrivacySettings(CalendarSettingsCompletion completion) {
    routeCalendarPrivacySettings([](NSURL* url, NSWorkspaceOpenConfiguration* configuration, CalendarSettingsCompletion done) {
        [NSWorkspace.sharedWorkspace openURL:url configuration:configuration
            completionHandler:^(NSRunningApplication* application, NSError* error) {
                const bool opened = application != nil && error == nil;
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (opened) done({});
                    else done(ii::core::fail(ii::core::ErrorCode::failed, "Cannot open calendar privacy settings"));
                });
            }];
    }, std::move(completion));
}

// The OS opens its own permission page; no authorization is inferred or changed.
ii::core::Result<void> openNativeRemindersPrivacySettings() {
    if (!NSThread.isMainThread)
        return ii::core::fail(ii::core::ErrorCode::wrong_executor, "Settings require the UI thread");
    NSURL* url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_Reminders"];
    if (url && [NSWorkspace.sharedWorkspace openURL:url]) return {};
    return ii::core::fail(ii::core::ErrorCode::failed, "Cannot open Reminders privacy settings");
}

