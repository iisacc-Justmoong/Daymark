#import "CalendarNotificationPresentationMac.h"
#import <Foundation/Foundation.h>

// Exercise only the delegate callback: no app, system notification center,
// permission prompt, or real notification is opened during this test.
int main() {
    @autoreleasepool {
        auto *delegate = [DMCalendarNotificationPresentationDelegate new];
        __block BOOL called = NO;
        __block UNNotificationPresentationOptions received = 0;
        auto *center = (UNUserNotificationCenter *)[NSObject new];
        auto *notification = (UNNotification *)[NSObject new];
        [delegate userNotificationCenter:center willPresentNotification:notification
                   withCompletionHandler:^(UNNotificationPresentationOptions options) {
                       called = YES;
                       received = options;
                   }];
        if (!called) return 1;
        if (@available(macOS 11.0, *)) {
            if (!(received & UNNotificationPresentationOptionBanner) || !(received & UNNotificationPresentationOptionList)) return 2;
        } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
            if (!(received & UNNotificationPresentationOptionAlert)) return 3;
#pragma clang diagnostic pop
        }
    }
    return 0;
}
