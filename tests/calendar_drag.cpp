#include "CalendarDrag.h"
#include <cmath>
#include <stdexcept>

static void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int main() {
    using namespace iiCalendarIntegration;
    Event event;
    event.id = "one"; event.title = "Planning";
    event.schedule = TimedSchedule{{Instant::parse("2026-11-25T10:07:30Z"), Instant::parse("2026-11-25T11:07:30Z")}, "UTC"};
    CalendarDragContext context;
    context.event = event; context.occurrenceStart = event.range()->start;
    context.firstDay = Date(2026, 11, 23); context.sourceDay = 2;
    context.dayWidth = 100; context.dayX = 20; context.sourceTop = 607 * 64.0 / 60.0;
    context.pressY = 8; context.viewportStart = 0; context.viewportHeight = 1536;
    context.singleOccurrence = true;
    const auto moved = calendarPlanDrag(context, 100, 8);
    require(moved.valid && moved.dayIndex == 3, "A week drag did not select the target day");
    const auto schedule = std::get<TimedSchedule>(moved.schedule);
    require(schedule.range.start == Instant::parse("2026-11-26T10:15:00Z") &&
            schedule.range.end == Instant::parse("2026-11-26T11:15:00Z"), "The drag did not snap while preserving duration");
    require(moved.label == "10:15–11:15" && moved.feedback.find("Thu 2026-11-26") != std::string::npos &&
            moved.feedback.find("This event only") != std::string::npos, "The preview did not describe its target and scope");
    require(std::abs(moved.left - 352) < 0.01 && std::abs(moved.top - 658) < 0.01,
            "The outline was not positioned at the snapped grid location");
    auto scaled = context; scaled.hourHeight = 40; scaled.sourceTop = 607 * 40.0 / 60.0; scaled.viewportHeight = 960;
    const auto scaledMove = calendarPlanDrag(scaled, 100, 5);
    require(scaledMove.valid && std::get<TimedSchedule>(scaledMove.schedule) == schedule &&
            std::abs(scaledMove.top - 412) < 0.01,
            "The changed timeline scale did not preserve the drag's time and outline");
    const auto outside = calendarPlanDrag(context, -500, 0);
    require(!outside.valid && outside.feedback.find("displayed week") != std::string::npos && outside.dayIndex == 0,
            "An out-of-week drop was allowed or did not retain an edge indicator");
    auto shortViewport = context; shortViewport.viewportStart = 512; shortViewport.viewportHeight = 640;
    const auto below = calendarPlanDrag(shortViewport, 0, 600);
    require(!below.valid && below.feedback.find("visible time grid") != std::string::npos,
            "A pointer outside the visible grid remained a valid target");
    const auto above = calendarPlanDrag(shortViewport, 0, -160);
    require(!above.valid, "A pointer above the current viewport remained valid");
    shortViewport.viewportStart = 480;
    require(calendarPlanDrag(shortViewport, 0, -160).valid, "A changed viewport did not update the drop boundary");
    auto readonly = context; readonly.writable = false;
    const auto denied = calendarPlanDrag(readonly, 100, 0);
    require(!denied.valid && denied.feedback.find("read-only") != std::string::npos,
            "A read-only calendar offered a valid target");
    auto task = context; task.event.kind = EventKind::Task;
    require(!calendarPlanDrag(task, 100, 0).valid, "A task was offered as a movable event");

    auto spring = context;
    spring.displayZone = TimeZone("America/New_York"); spring.firstDay = Date(2027, 3, 8); spring.sourceDay = 6;
    spring.event.schedule = TimedSchedule{{Instant::parse("2027-03-14T06:30:00Z"), Instant::parse("2027-03-14T07:30:00Z")}, "America/New_York"};
    spring.occurrenceStart = spring.event.range()->start; spring.sourceTop = 90 * 64.0 / 60.0;
    require(!calendarPlanDrag(spring, 0, 32).valid, "A nonexistent spring-forward time was accepted");
    auto autumn = spring; autumn.firstDay = Date(2026, 10, 26);
    autumn.event.schedule = TimedSchedule{{Instant::parse("2026-11-01T04:30:00Z"), Instant::parse("2026-11-01T05:30:00Z")}, "America/New_York"};
    autumn.occurrenceStart = autumn.event.range()->start; autumn.sourceTop = 30 * 64.0 / 60.0;
    require(!calendarPlanDrag(autumn, 0, 32).valid, "An ambiguous fall-back time was accepted");

    auto allDay = context; allDay.allDay = true; allDay.sourceDay = 3;
    allDay.event.schedule = AllDaySchedule{Date(2026, 11, 26), Date(2026, 11, 28), "UTC"};
    allDay.occurrenceStart = allDay.event.range()->start; allDay.sourceTop = 4; allDay.viewportHeight = 32;
    const auto allMoved = calendarPlanDrag(allDay, 100, 0);
    require(allMoved.valid && std::get<AllDaySchedule>(allMoved.schedule) == AllDaySchedule{Date(2026, 11, 27), Date(2026, 11, 29), "UTC"},
            "An all-day drag lost its exclusive date span");
    require(!calendarPlanDrag(allDay, 100, 40).valid, "An all-day drop outside its area was accepted");

    auto spanning = allDay;
    spanning.event.schedule = TimedSchedule{{Instant::parse("2026-11-26T23:00:00Z"), Instant::parse("2026-11-27T02:00:00Z")}, "UTC"};
    spanning.occurrenceStart = spanning.event.range()->start;
    const auto movedSpanning = calendarPlanDrag(spanning, 100, 0);
    require(movedSpanning.valid && std::get<TimedSchedule>(movedSpanning.schedule).range.start == Instant::parse("2026-11-27T23:00:00Z") &&
            std::get<TimedSchedule>(movedSpanning.schedule).range.end == Instant::parse("2026-11-28T02:00:00Z"),
            "Dragging a timed multi-day item in the all-day area did not retain its time and duration");
    auto missing = spanning; missing.displayZone = TimeZone("America/New_York");
    missing.firstDay = Date(2027, 3, 8); missing.sourceDay = 5;
    missing.event.schedule = TimedSchedule{{Instant::parse("2027-03-13T07:30:00Z"), Instant::parse("2027-03-14T09:00:00Z")}, "America/New_York"};
    missing.occurrenceStart = missing.event.range()->start;
    require(!calendarPlanDrag(missing, 100, 0).valid, "A multi-day move accepted a missing daylight-saving time");
}
