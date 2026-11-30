#pragma once
#include <iiCalendarIntegration>
#include <string>
#include <vector>

// A representative, non-overlapping free interval in the displayed local day.
// The value owns its data and does not reserve the provider's calendar time.
struct CalendarFreeSlot final {
    std::string id, label;
    iiCalendarIntegration::Date date;
    iiCalendarIntegration::TimeRange range;
    int startMinute = 0, endMinute = 0;
    bool operator==(const CalendarFreeSlot&) const = default;
};

// Return 90-minute candidates for the week containing anchor. All supplied
// busy events block the result, irrespective of display visibility. The caller
// supplies the clock cutoff, time zone and complete calendar snapshot. No I/O
// or mutation occurs. Invalid recurrence/time-zone data propagates as failure.
[[nodiscard]] std::vector<CalendarFreeSlot> calendarFindFreeSlots(
    const std::vector<iiCalendarIntegration::Event>& events,
    iiCalendarIntegration::Date anchor, const iiCalendarIntegration::TimeZone& zone,
    iiCalendarIntegration::Instant notBefore);

// Search exactly the days visible in a customized week, using the same complete
// event snapshot and cutoff as the ordinary seven-day search.
[[nodiscard]] std::vector<CalendarFreeSlot> calendarFindFreeSlotsInRange(
    const std::vector<iiCalendarIntegration::Event>& events,
    iiCalendarIntegration::Date first, int dayCount, const iiCalendarIntegration::TimeZone& zone,
    iiCalendarIntegration::Instant notBefore);
