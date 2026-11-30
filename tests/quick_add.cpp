#include "CalendarQuickAdd.h"
#include <stdexcept>

static void check(bool value) { if (!value) throw std::runtime_error("Quick-add assertion failed"); }
int main() {
    using iiCalendarIntegration::Date;
    const auto parsed = parseQuickAdd("Tidal Archive review Fri 2–3pm /Studio", Date(2026, 10, 23), "Asia/Seoul");
    check(parsed && parsed->title == "Tidal Archive review" && parsed->location == "Studio");
    check(parsed->start == "2026-10-23 14:00" && parsed->end == "2026-10-23 15:00");
    const auto overnight = parseQuickAdd("Night shift Mon 23:15-01:00 /Office", Date(2026, 10, 23), "Asia/Seoul");
    check(overnight && overnight->start == "2026-10-26 23:15" && overnight->end == "2026-10-27 01:00");
    const auto noon = parseQuickAdd("Lunch Fri 11-1pm", Date(2026, 10, 23), "Asia/Seoul");
    check(noon && noon->start == "2026-10-23 11:00" && noon->end == "2026-10-23 13:00");
    const auto midnight = parseQuickAdd("Late work Fri 11-12am", Date(2026, 10, 23), "Asia/Seoul");
    check(midnight && midnight->start == "2026-10-23 23:00" && midnight->end == "2026-10-24 00:00");
    check(!parseQuickAdd("just a title", Date(2026, 10, 23), "Asia/Seoul"));
    check(!parseQuickAdd("Invalid Fri 25-26 /Home", Date(2026, 10, 23), "Asia/Seoul"));
    check(!parseQuickAdd("Missing hour Sun 2:30-3:30am", Date(2026, 3, 8), "America/New_York"));
    check(!quickAddHasScheduleHint("Budget review"));
    check(quickAddHasScheduleHint("Review Fri"));
    check(quickAddHasScheduleHint("Review Fry 2–3pm"));
    check(quickAddHasScheduleHint("Review Fri 25-26"));
    check(quickAddHasScheduleHint("Review 09:30"));
}
