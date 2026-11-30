#import "CalendarNotificationPresentationMac.h"

@implementation DMCalendarNotificationPresentationDelegate
// The system owns the completion callback until this method returns. Request
// visible presentation once, leaving delivery and user settings to macOS.
- (void)userNotificationCenter:(UNUserNotificationCenter *)center
       willPresentNotification:(UNNotification *)notification
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))completionHandler {
    (void)center;
    (void)notification;
    if (@available(macOS 11.0, *)) {
        completionHandler(UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList);
    } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        completionHandler(UNNotificationPresentationOptionAlert);
#pragma clang diagnostic pop
    }
}
@end
