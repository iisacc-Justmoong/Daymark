#include "CalendarNotifications.h"
#include <iostream>
#include <stdexcept>

using namespace iiCalendarIntegration;
static void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
int main() {
    try {
        Event series; series.id = "series"; series.calendarId = "work"; series.title = "Daily";
        series.schedule = TimedSchedule{{Instant::parse("2026-11-28T10:00:00Z"), Instant::parse("2026-11-28T11:00:00Z")}, "UTC"};
        series.recurrence.frequency = Frequency::Daily; series.recurrence.count = 4;
        series.recurrence.excluded.push_back(Instant::parse("2026-11-29T10:00:00Z"));
        series.alarms.push_back({Duration(600)});
        Event completed = series; completed.id = "completed"; completed.kind = EventKind::Task; completed.status = EventStatus::Completed;
        Event hidden = series; hidden.id = "hidden"; hidden.calendarId = "other";
        const auto now = Instant::parse("2026-11-28T09:00:00Z");
        const auto result = calendarPlanNotifications({series, completed, hidden}, {"work"}, now, Duration(10 * 86400), 64);
        check(result.items.size() == 3 && !result.truncated, "Repeating or excluded notification occurrences were incorrect");
        check(result.items[0].due == Instant::parse("2026-11-28T09:50:00Z"), "Notification lead time was incorrect");
        check(result.items[1].due == Instant::parse("2026-11-30T09:50:00Z"), "Excluded occurrence generated a notification");
        check(result.items[0].id != result.items[1].id, "Occurrences shared a notification identity");
        const auto limited = calendarPlanNotifications({series}, {"work"}, now, Duration(10 * 86400), 1);
        check(limited.items.size() == 1 && limited.truncated, "Notification capacity was not reported");
        const auto removed = calendarPlanNotifications({}, {"work"}, now, Duration(10 * 86400), 64);
        check(removed.items.empty(), "Removed events left planned notifications");
        Event unresolved = series; unresolved.properties["external.remindersUnresolved"] = "true";
        check(calendarPlanNotifications({unresolved}, {"work"}, now, Duration(10 * 86400), 64).incomplete,
              "An unsupported provider reminder was silently treated as scheduled");
        Event allDay; allDay.id = "dst"; allDay.calendarId = "work"; allDay.title = "All day";
        allDay.schedule = AllDaySchedule{Date(2026, 3, 8), Date(2026, 3, 9), "America/New_York"};
        allDay.recurrence.frequency = Frequency::Daily; allDay.recurrence.count = 2;
        allDay.alarms.push_back({Duration(3600)});
        const auto dst = calendarPlanNotifications({allDay}, {"work"}, Instant::parse("2026-03-07T00:00:00Z"), Duration(4 * 86400), 64);
        check(dst.items.size() == 2 && dst.items[0].due == Instant::parse("2026-03-08T04:00:00Z") &&
              dst.items[1].due == Instant::parse("2026-03-09T03:00:00Z"), "All-day reminders lost the daylight-saving boundary");
        std::cout << "Notification planning passed\n";
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
