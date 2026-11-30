#pragma once
#include <iiCalendarIntegration>
#include <string>

// Immutable inputs captured for one pointer gesture. The caller owns the
// event snapshot and viewport measurements; planning performs no writes or I/O.
struct CalendarDragContext final {
    iiCalendarIntegration::Event event;
    iiCalendarIntegration::Instant occurrenceStart;
    iiCalendarIntegration::TimeZone displayZone;
    iiCalendarIntegration::Date firstDay;
    int sourceDay = 0, dayCount = 7;
    double dayWidth = 0, dayX = 0, sourceTop = 0, pressY = 0;
    double viewportStart = 0, viewportHeight = 0;
    double gutter = 48, hourHeight = 64;
    bool allDay = false, writable = true, singleOccurrence = false;
    std::string unavailableReason;
};

// A proposal owns both its visual geometry and the exact schedule to commit.
// Invalid proposals retain a visible edge indicator but never contain a write.
struct CalendarDragPlan final {
    bool valid = false, unchanged = false, allDay = false;
    int dayIndex = 0;
    double left = 0, top = 0, width = 0, height = 0;
    std::string label, feedback;
    iiCalendarIntegration::Schedule schedule;
};

// Translate a gesture from the captured source into a 15-minute wall-clock
// proposal. Coordinates are logical pixels in the displayed week. Ambiguous
// or missing local times and out-of-viewport targets return invalid plans.
[[nodiscard]] CalendarDragPlan calendarPlanDrag(const CalendarDragContext& context, double dx, double dy);
