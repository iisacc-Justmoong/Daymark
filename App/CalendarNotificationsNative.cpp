#include "CalendarNotificationsNative.h"
#include "LoginViewModel.h"

void configureCalendarNotifications(LoginViewModel& model, ii::runtime::Application&) {
    model.setNotificationRequest([](CalendarNotificationPlan plan, auto done) {
        if (plan.items.empty()) done(true, "");
        else done(false, "System reminders are not supported on this platform.");
    });
}
