#include "CalendarAvailability.h"
#include "CalendarWorkspace.h"
#include <algorithm>
#include <stdexcept>

static void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int main() {
    using namespace iiCalendarIntegration;
    CalendarWorkspace workspace("owner");
    const auto work = workspace.createCalendar("Work");
    const auto personal = workspace.createCalendar("Personal");
    const auto meeting = workspace.createEvent(work.id, "Work", "2026-12-07T09:00:00Z", "2026-12-07T10:00:00Z");
    const auto privateMeeting = workspace.createEvent(personal.id, "Personal", "2026-12-07T11:00:00Z", "2026-12-07T12:00:00Z");
    CalendarEventDraft day;
    day.calendarId = personal.id; day.title = "Travel"; day.start = "2026-12-08"; day.end = "2026-12-09";
    day.zone = "UTC"; day.allDay = true;
    workspace.createEvent(day);
    CalendarEventDraft repeat;
    repeat.calendarId = work.id; repeat.title = "Weekly"; repeat.start = "2026-12-02 13:00";
    repeat.end = "2026-12-02 14:00"; repeat.zone = "UTC"; repeat.repeat = Frequency::Weekly;
    workspace.createEvent(repeat);
    auto events = workspace.allEvents();
    auto freeEvent = meeting; freeEvent.id = "free"; freeEvent.busy = false;
    freeEvent.schedule = TimedSchedule{{Instant::parse("2026-12-07T12:00:00Z"), Instant::parse("2026-12-07T12:30:00Z")}, "UTC"};
    events.push_back(freeEvent);
    auto cancelled = freeEvent; cancelled.id = "cancelled"; cancelled.busy = true; cancelled.status = EventStatus::Cancelled;
    events.push_back(cancelled);
    auto excluded = freeEvent; excluded.id = "excluded"; excluded.busy = true;
    excluded.recurrence.excluded.push_back(excluded.range()->start); events.push_back(excluded);
    const auto slots = calendarFindFreeSlots(events, Date(2026, 12, 7), TimeZone("UTC"), Instant::parse("2026-12-07T09:00:00Z"));
    const auto desired = TimeRange{Instant::parse("2026-12-07T12:00:00Z"), Instant::parse("2026-12-07T13:30:00Z")};
    require(std::ranges::any_of(slots, [&](const auto& slot) { return slot.range == desired; }),
            "The work and personal calendars did not yield the expected 90-minute candidate");
    for (const auto& slot : slots) {
        require(slot.range.end - slot.range.start == Duration(90 * 60), "A candidate was not 90 minutes");
        require(!slot.range.overlaps(*meeting.range()) && !slot.range.overlaps(*privateMeeting.range()), "A candidate overlaps a busy account");
        require(slot.date != Date(2026, 12, 8), "A busy all-day event was ignored");
        require(!slot.range.overlaps({Instant::parse("2026-12-09T13:00:00Z"), Instant::parse("2026-12-09T14:00:00Z")}),
                "A recurring occurrence was ignored");
    }
    const auto custom = calendarFindFreeSlotsInRange(events, Date(2026, 12, 6), 5, TimeZone("UTC"),
                                                      Instant::parse("2026-12-06T00:00:00Z"));
    require(std::ranges::any_of(custom, [](const auto& slot) { return slot.date == Date(2026, 12, 6); }) &&
            std::ranges::none_of(custom, [](const auto& slot) { return slot.date < Date(2026, 12, 6) || slot.date > Date(2026, 12, 10); }),
            "Free-time candidates did not follow the displayed custom week");
    require(std::ranges::none_of(custom, [&](const auto& slot) { return slot.range.overlaps(*privateMeeting.range()); }),
            "A hidden-calendar event did not block the customized week");
    const TimeZone newYork("America/New_York");
    const auto dst = calendarFindFreeSlots({}, Date(2027, 3, 8), newYork, Instant::parse("2027-03-14T05:00:00Z"));
    for (const auto& slot : dst) {
        require(slot.range.end - slot.range.start == Duration(90 * 60), "DST changed the actual candidate length");
        const auto start = newYork.at(slot.range.start).local;
        if (start.date == Date(2027, 3, 14))
            require(start.time.hour() != 1 && start.time.hour() != 2, "A candidate crossed a missing local hour");
    }
    const auto repeatedHour = calendarFindFreeSlots({}, Date(2026, 10, 26), newYork, Instant::parse("2026-11-01T04:00:00Z"));
    for (const auto& slot : repeatedHour) {
        require(slot.range.end - slot.range.start == Duration(90 * 60), "DST changed the repeated-hour duration");
        const auto start = newYork.at(slot.range.start).local;
        if (start.date == Date(2026, 11, 1))
            require(start.time.hour() >= 2, "A candidate used an ambiguous or repeated local hour");
    }
}
