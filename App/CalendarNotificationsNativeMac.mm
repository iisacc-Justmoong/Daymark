#include "CalendarNotificationsNative.h"
#include "LoginViewModel.h"
#import "CalendarNotificationPresentationMac.h"
#import <UserNotifications/UserNotifications.h>
#import <Foundation/Foundation.h>
#include <set>

namespace {
// Each scheduler has its own serial queue. Notifications are reconciled in
// order and a failed addition never causes older pending reminders to be removed.
struct Scheduler final {
    dispatch_queue_t queue = dispatch_queue_create("com.iisacc.daymark.notifications", DISPATCH_QUEUE_SERIAL);
    DMCalendarNotificationPresentationDelegate *delegate = [DMCalendarNotificationPresentationDelegate new];
};
NSString *native(const std::string& value) {
    return [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding];
}
bool wait(dispatch_semaphore_t semaphore, int seconds) {
    return dispatch_semaphore_wait(semaphore, dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(seconds) * NSEC_PER_SEC)) == 0;
}
std::pair<bool, std::string> reconcile(const CalendarNotificationPlan& plan) {
    @autoreleasepool {
        UNUserNotificationCenter *center = [UNUserNotificationCenter currentNotificationCenter];
        if (!center) return {false, "System reminders are unavailable."};
        if (!plan.items.empty()) {
            dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);
            __block UNAuthorizationStatus authorization = UNAuthorizationStatusNotDetermined;
            [center getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *settings) {
                authorization = settings.authorizationStatus; dispatch_semaphore_signal(semaphore);
            }];
            if (!wait(semaphore, 10)) return {false, "Could not check notification permission."};
            if (authorization == UNAuthorizationStatusNotDetermined) {
                dispatch_semaphore_t permission = dispatch_semaphore_create(0);
                __block BOOL granted = NO;
                [center requestAuthorizationWithOptions:UNAuthorizationOptionAlert completionHandler:^(BOOL value, NSError *) {
                    granted = value; dispatch_semaphore_signal(permission);
                }];
                if (!wait(permission, 45)) return {false, "Notification permission is still pending. Refresh Daymark after responding."};
                if (!granted) return {false, "Notifications are not allowed. Enable them in System Settings."};
            } else if (authorization == UNAuthorizationStatusDenied) {
                return {false, "Notifications are not allowed. Enable them in System Settings."};
            }
        }
        std::set<std::string> desired;
        for (const auto& item : plan.items) {
            NSString *identifier = native(item.id), *title = native(item.title);
            if (!identifier || !title) return {false, "A reminder contains invalid text."};
            desired.insert(item.id);
            // Calendar triggers have second precision; round up so an alert is
            // never delivered before a subsecond deadline.
            NSDate *date = [NSDate dateWithTimeIntervalSince1970:static_cast<double>(item.due.seconds()) + (item.due.fraction() ? 1.0 : 0.0)];
            NSCalendar *calendar = [[NSCalendar alloc] initWithCalendarIdentifier:NSCalendarIdentifierGregorian];
            calendar.timeZone = [NSTimeZone timeZoneForSecondsFromGMT:0];
            NSDateComponents *parts = [calendar components:(NSCalendarUnitYear | NSCalendarUnitMonth | NSCalendarUnitDay |
                NSCalendarUnitHour | NSCalendarUnitMinute | NSCalendarUnitSecond) fromDate:date];
            parts.timeZone = calendar.timeZone; parts.calendar = calendar;
            UNMutableNotificationContent *content = [UNMutableNotificationContent new];
            content.title = title; content.body = @"Calendar reminder";
            UNCalendarNotificationTrigger *trigger = [UNCalendarNotificationTrigger triggerWithDateMatchingComponents:parts repeats:NO];
            UNNotificationRequest *request = [UNNotificationRequest requestWithIdentifier:identifier content:content trigger:trigger];
            dispatch_semaphore_t completion = dispatch_semaphore_create(0);
            __block NSError *failure = nil;
            [center addNotificationRequest:request withCompletionHandler:^(NSError *error) { failure = error; dispatch_semaphore_signal(completion); }];
            if (!wait(completion, 10) || failure) return {false, "The system did not confirm all reminders. Check notification settings."};
        }
        dispatch_semaphore_t query = dispatch_semaphore_create(0);
        __block NSArray<UNNotificationRequest *> *pending = nil;
        [center getPendingNotificationRequestsWithCompletionHandler:^(NSArray<UNNotificationRequest *> *items) {
            pending = items; dispatch_semaphore_signal(query);
        }];
        if (!wait(query, 10) || !pending) return {false, "Could not reconcile scheduled reminders."};
        NSMutableArray<NSString *> *obsolete = [NSMutableArray array];
        for (UNNotificationRequest *item in pending) {
            NSString *identifier = item.identifier;
            if (![identifier hasPrefix:@"daymark:"]) continue;
            const char *raw = identifier.UTF8String;
            if (raw && !desired.contains(raw)) [obsolete addObject:identifier];
        }
        if (obsolete.count) [center removePendingNotificationRequestsWithIdentifiers:obsolete];
        return {true, {}};
    }
}
}
void configureCalendarNotifications(LoginViewModel& model, ii::runtime::Application& app) {
    auto state = std::make_shared<Scheduler>();
    // The center's delegate is weak; the scheduler keeps it alive with the model.
    [UNUserNotificationCenter currentNotificationCenter].delegate = state->delegate;
    auto sender = app.event_loop().sender();
    model.setNotificationRequest([state, sender](CalendarNotificationPlan plan, auto completion) {
        dispatch_async(state->queue, ^{
            auto result = reconcile(plan);
            (void)sender.post([completion, result = std::move(result)]() mutable { completion(result.first, std::move(result.second)); });
        });
    });
}
