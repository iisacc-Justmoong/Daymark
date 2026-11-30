#include "CalendarAvailability.h"
#include <algorithm>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace {
using namespace iiCalendarIntegration;
constexpr int durationMinutes = 90;
constexpr int stepMinutes = 15;

// Format the candidate in the same local clock used by the weekly grid.
std::string minuteLabel(int minute) {
    std::ostringstream out;
    out << std::setfill('0') << std::setw(2) << minute / 60 << ':' << std::setw(2) << minute % 60;
    return out.str();
}

// Midnight at the end of the row belongs to the following calendar date.
Instant resolveMinute(const TimeZone& zone, Date date, int minute) {
    if (minute == 1440) { date = date.addDays(1); minute = 0; }
    return zone.resolve({date, Time(static_cast<unsigned>(minute / 60), static_cast<unsigned>(minute % 60))},
                        AmbiguousTime::Reject, MissingTime::Reject);
}
}

std::vector<CalendarFreeSlot> calendarFindFreeSlots(const std::vector<Event>& events, Date anchor,
                                                     const TimeZone& zone, Instant notBefore) {
    const auto first = anchor.addDays(-static_cast<int>(anchor.weekday() - 1));
    return calendarFindFreeSlotsInRange(events, first, 7, zone, notBefore);
}

std::vector<CalendarFreeSlot> calendarFindFreeSlotsInRange(const std::vector<Event>& events, Date first, int dayCount,
                                                            const TimeZone& zone, Instant notBefore) {
    if (dayCount < 1 || dayCount > 7) throw std::invalid_argument("Invalid visible day count");
    const TimeRange week{zone.dayRange(first).start, zone.dayRange(first.addDays(dayCount - 1)).end};
    const CalendarRegistry registry;
    std::vector<TimeRange> busy;
    for (const auto& event : events) {
        if (!event.busy || event.status == EventStatus::Cancelled) continue;
        const auto range = event.range();
        if (!range || range->end <= range->start) continue;
        if (event.recurrence == RecurrenceRule{}) {
            if (range->overlaps(week)) busy.push_back(*range);
        } else {
            for (const auto& occurrence : expand(event, week, registry)) busy.push_back(occurrence.range);
        }
    }
    std::sort(busy.begin(), busy.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
    std::vector<TimeRange> merged;
    for (const auto& range : busy) {
        if (merged.empty() || merged.back().end < range.start) merged.push_back(range);
        else merged.back().end = std::max(merged.back().end, range.end);
    }

    std::vector<CalendarFreeSlot> slots;
    for (int day = 0; day < dayCount; ++day) {
        const auto date = first.addDays(day);
        for (int minute = 0; minute + durationMinutes <= 1440;) {
            bool accepted = false;
            try {
                const TimeRange range{resolveMinute(zone, date, minute), resolveMinute(zone, date, minute + durationMinutes)};
                if (range.start >= notBefore && range.end - range.start == Duration(durationMinutes * 60) &&
                    std::ranges::none_of(merged, [&](const auto& occupied) { return occupied.overlaps(range); })) {
                    const auto label = minuteLabel(minute) + "–" + minuteLabel(minute + durationMinutes);
                    slots.push_back({date.toString() + "/" + std::to_string(minute), label, date, range, minute, minute + durationMinutes});
                    accepted = true;
                }
            } catch (const std::invalid_argument&) {
                // Missing and ambiguous wall-clock times are never suggested.
            }
            minute += accepted ? durationMinutes : stepMinutes;
        }
    }
    return slots;
}
