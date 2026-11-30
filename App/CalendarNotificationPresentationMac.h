#pragma once
#import <UserNotifications/UserNotifications.h>

// Adapts a foreground notification to system presentation. The owning scheduler
// retains this delegate for as long as its application model is alive.
@interface DMCalendarNotificationPresentationDelegate : NSObject <UNUserNotificationCenterDelegate>
@end
