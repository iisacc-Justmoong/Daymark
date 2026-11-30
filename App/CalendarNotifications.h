#pragma once
#include <iiCalendarIntegration>
#include <set>

// An owning, deterministic notification plan; the host owns OS permission and
// delivers it. IDs contain no event title and remain stable across refreshes.
struct CalendarNotification final {
    std::string id, title;
    iiCalendarIntegration::Instant due;
    bool operator==(const CalendarNotification&) const = default;
};
struct CalendarNotificationPlan final {
    std::vector<CalendarNotification> items;
    bool truncated = false, incomplete = false;
    bool operator==(const CalendarNotificationPlan&) const = default;
};
// Host-injected bounds keep the OS queue and recurrence expansion finite.
struct CalendarNotificationPolicy final {
    iiCalendarIntegration::Duration horizon{365 * 86400};
    iiCalendarIntegration::Duration refreshInterval{5 * 60};
    std::size_t maximum = 64;
};

// Expand only explicitly allowed calendars, using caller-supplied time and
// horizon. Completed or cancelled items cannot generate notifications.
// Throws on invalid inputs or expansion limits and never accesses the OS.
[[nodiscard]] CalendarNotificationPlan calendarPlanNotifications(
    const std::vector<iiCalendarIntegration::Event>& events, const std::set<std::string>& allowedCalendars,
    iiCalendarIntegration::Instant now, iiCalendarIntegration::Duration horizon, std::size_t maximum);
