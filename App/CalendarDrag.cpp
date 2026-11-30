#include "CalendarDrag.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace {
using namespace iiCalendarIntegration;

// Show the same local date and clock that the proposal resolves to an instant.
std::string dateLabel(Date date) {
    constexpr std::array names{"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    return std::string(names.at(date.weekday() - 1)) + " " + date.toString();
}
std::string timeLabel(Time time) {
    std::ostringstream output;
    output << std::setfill('0') << std::setw(2) << time.hour() << ':' << std::setw(2) << time.minute();
    return output.str();
}

// A preview is clipped to the destination day, like the visible event segment.
int minute(Time time, bool roundUp) {
    return static_cast<int>((time.secondOfDay() + (roundUp ? 59 + (time.fraction() != 0 ? 1 : 0) : 0)) / 60);
}
}

CalendarDragPlan calendarPlanDrag(const CalendarDragContext& context, double dx, double dy) {
    using namespace iiCalendarIntegration;
    CalendarDragPlan result;
    result.allDay = context.allDay;
    result.dayIndex = std::clamp(context.sourceDay, 0, std::max(0, context.dayCount - 1));
    const auto fail = [&](std::string reason) {
        result.valid = false; result.feedback = std::move(reason); result.label = "Cannot drop";
        return result;
    };
    if (context.dayCount <= 0 || context.dayCount > 7 || context.sourceDay < 0 || context.sourceDay >= context.dayCount ||
        !std::isfinite(context.dayWidth) || context.dayWidth <= 0 || !std::isfinite(context.dayX) ||
        !std::isfinite(context.sourceTop) || !std::isfinite(context.pressY) || !std::isfinite(context.viewportStart) ||
        !std::isfinite(context.viewportHeight) || context.viewportHeight <= 0 || !std::isfinite(context.gutter) ||
        !std::isfinite(context.hourHeight) || context.hourHeight <= 0)
        return fail("The calendar grid is unavailable.");
    const double proposedX = context.sourceDay * context.dayWidth + context.dayX + (std::isfinite(dx) ? dx : 0);
    const double maxX = context.dayWidth * context.dayCount;
    if (!std::isfinite(maxX)) return fail("The calendar grid is unavailable.");
    result.dayIndex = std::clamp(static_cast<int>(std::floor(std::clamp(proposedX, 0.0, std::nextafter(maxX, 0.0)) / context.dayWidth)),
                                 0, context.dayCount - 1);
    result.left = context.gutter + result.dayIndex * context.dayWidth + 4;
    result.width = std::max(1.0, context.dayWidth - 8);
    result.height = context.allDay ? 22.0 : 28.0;
    const auto visibleTop = context.allDay ? 0.0 : context.viewportStart;
    const auto visibleBottom = visibleTop + context.viewportHeight;
    const auto rawTop = context.sourceTop + (std::isfinite(dy) ? dy : 0) - (context.allDay ? context.viewportStart : 0);
    result.top = std::clamp(rawTop, visibleTop, std::max(visibleTop, visibleBottom - result.height));
    if (!std::isfinite(dx) || !std::isfinite(dy)) return fail("Cannot drop at this position.");
    if (proposedX < 0 || proposedX >= maxX) return fail("Drop inside the displayed week.");
    const auto pointerY = context.sourceTop + context.pressY + dy;
    if (pointerY < context.viewportStart || pointerY >= context.viewportStart + context.viewportHeight)
        return fail(context.allDay ? "Drop inside the all-day area." : "Drop inside the visible time grid.");
    if (!context.writable) return fail(context.unavailableReason.empty() ? "This calendar is read-only." : context.unavailableReason);
    if (context.event.kind != EventKind::Event || !context.event.range()) return fail("This item cannot be moved.");
    try {
        if (const auto* allDay = std::get_if<AllDaySchedule>(&context.event.schedule)) {
            if (!context.allDay) return fail("Drop all-day events in the all-day area.");
            const auto first = TimeZone(allDay->zone).at(context.occurrenceStart).local.date.addDays(result.dayIndex - context.sourceDay);
            const auto last = first.addDays(allDay->end.epochDay() - allDay->start.epochDay());
            result.unchanged = result.dayIndex == context.sourceDay;
            if (result.unchanged) return fail("Choose a different day.");
            result.schedule = AllDaySchedule{first, last, allDay->zone};
            result.label = "All-day";
            result.feedback = dateLabel(first) + " · All-day";
            if (last.epochDay() - first.epochDay() > 1) result.feedback += " – " + dateLabel(last.addDays(-1));
        } else if (const auto* timed = std::get_if<TimedSchedule>(&context.event.schedule)) {
            const auto original = context.displayZone.at(context.occurrenceStart).local;
            Instant moved;
            if (context.allDay) {
                // A timed multi-day item in this area moves horizontally while
                // retaining its exact wall-clock time and elapsed duration.
                const auto date = original.date.addDays(result.dayIndex - context.sourceDay);
                moved = context.displayZone.resolve({date, original.time}, AmbiguousTime::Reject, MissingTime::Reject);
            } else {
                const auto originalMinutes = original.time.hour() * 60.0 + original.time.minute() +
                    original.time.second() / 60.0 + static_cast<double>(original.time.fraction()) / 60e18;
                const auto snapped = std::round((originalMinutes + dy * 60.0 / context.hourHeight) / 15.0) * 15.0;
                if (!std::isfinite(snapped) || std::abs(snapped) > 8 * 1440) return fail("Drop inside the visible time grid.");
                const auto wholeMinutes = static_cast<int>(snapped);
                auto extraDays = wholeMinutes / 1440, clock = wholeMinutes % 1440;
                if (clock < 0) { clock += 1440; --extraDays; }
                const auto date = original.date.addDays(result.dayIndex - context.sourceDay + extraDays);
                moved = context.displayZone.resolve({date, Time(static_cast<unsigned>(clock / 60), static_cast<unsigned>(clock % 60))},
                                                    AmbiguousTime::Reject, MissingTime::Reject);
            }
            result.unchanged = moved == context.occurrenceStart;
            if (result.unchanged) return fail("Choose a different time or day.");
            const auto end = moved + (timed->range.end - timed->range.start);
            const auto startLocal = context.displayZone.at(moved).local;
            const auto endLocal = context.displayZone.at(end).local;
            if (!context.allDay) {
                const auto columnDate = context.firstDay.addDays(result.dayIndex);
                const auto day = context.displayZone.dayRange(columnDate);
                const auto clippedStart = std::max(moved, day.start), clippedEnd = std::min(end, day.end);
                if (clippedEnd <= clippedStart) return fail("Drop inside the target day.");
                auto firstMinute = clippedStart <= day.start ? 0 : minute(context.displayZone.at(clippedStart).local.time, false);
                auto lastMinute = clippedEnd >= day.end ? 1440 : minute(context.displayZone.at(clippedEnd).local.time, true);
                if (lastMinute <= firstMinute) return fail("The event crosses an ambiguous clock change.");
                result.top = firstMinute * context.hourHeight / 60.0 + 2;
                result.height = std::max(12.0, (lastMinute - firstMinute) * context.hourHeight / 60.0 - 4);
            }
            result.schedule = TimedSchedule{{moved, end}, timed->zone};
            result.label = timeLabel(startLocal.time) + "–" + timeLabel(endLocal.time);
            result.feedback = dateLabel(startLocal.date) + " · " + timeLabel(startLocal.time) + "–" +
                (endLocal.date == startLocal.date ? "" : dateLabel(endLocal.date) + " ") + timeLabel(endLocal.time);
        } else return fail("This item cannot be moved.");
        if (context.singleOccurrence) result.feedback += " · This event only";
        result.valid = true;
        return result;
    } catch (const std::exception&) {
        return fail("This local time is missing or ambiguous.");
    }
}
