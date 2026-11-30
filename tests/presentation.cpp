#include "CalendarPresentation.h"
#include "CalendarWorkspace.h"
#include "CalendarSetSchedule.h"
#include "CalendarAdditionalTimeZone.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

static void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

int main() {
    using iiCalendarIntegration::Date;
    {
        using iiCalendarIntegration::TimeZone;
        const auto hours = calendarAdditionalHours(Date(2026, 11, 1), TimeZone("UTC"), TimeZone("America/New_York"));
        check(hours.size() == 24 && hours[0].label.find("20:00") != std::string::npos &&
              hours[0].label.find("-1d") != std::string::npos &&
              hours[5].label.find("01:00") != std::string::npos && hours[5].label.find("GMT-4") != std::string::npos &&
              hours[6].label.find("01:00") != std::string::npos && hours[6].label.find("GMT-5") != std::string::npos,
              "Additional time-zone axis did not preserve date and daylight-saving offsets");
        const auto repeated = calendarAdditionalHours(Date(2026, 11, 1), TimeZone("America/New_York"), TimeZone("UTC"));
        const auto missing = calendarAdditionalHours(Date(2026, 3, 8), TimeZone("America/New_York"), TimeZone("UTC"));
        check(repeated.size() == 24 && missing.size() == 24 && repeated[1].label == "—" && missing[2].label == "—",
              "An ambiguous or missing primary wall time was given a fabricated conversion");
        const auto halfHour = calendarAdditionalHours(Date(2026, 10, 23), TimeZone("UTC"), TimeZone("Asia/Kathmandu"));
        check(halfHour.size() == 24 && halfHour[0].label.find("05:45") != std::string::npos &&
              halfHour[0].label.find("GMT+5:45") != std::string::npos,
              "Additional time-zone axis lost a non-hour offset");
        const iiCalendarIntegration::TimeRange range{iiCalendarIntegration::Instant::parse("2026-11-01T05:30:00Z"),
                                                      iiCalendarIntegration::Instant::parse("2026-11-01T06:30:00Z")};
        const auto favorites = calendarFavoriteTimes(range, {"America/New_York", "Asia/Seoul"});
        check(favorites.size() == 2 && favorites[0].id == "America/New_York" &&
              favorites[0].start.find("2026-11-01 01:30") != std::string::npos && favorites[0].start.find("GMT-4") != std::string::npos &&
              favorites[0].end.find("2026-11-01 01:30") != std::string::npos && favorites[0].end.find("GMT-5") != std::string::npos &&
              favorites[1].start.find("2026-11-01 14:30") != std::string::npos,
              "Favorite-zone event details did not convert each absolute endpoint independently");
    }
    {
        using iiCalendarIntegration::Instant;
        using iiCalendarIntegration::TimeZone;
        CalendarSetState scheduled; scheduled.sets.push_back({"set-1", "Work"});
        scheduled.sets.front().timeRule = {true, 31, 9 * 60, 18 * 60};
        const auto match = [&](const char* instant, const char* zone = "UTC") {
            return matchCalendarSetTime(scheduled, Instant::parse(instant), TimeZone(zone));
        };
        check(!match("2026-11-23T08:59:00Z") && match("2026-11-23T09:00:00Z") &&
              !match("2026-11-23T18:00:00Z") && !match("2026-11-22T12:00:00Z"),
              "Weekday activation did not respect inclusive start and exclusive end");
        scheduled.sets.push_back({"set-2", "Personal"}); scheduled.sets.back().timeRule = scheduled.sets.front().timeRule;
        check(match("2026-11-23T09:00:00Z")->setId == "set-1", "Overlapping rules did not use set order");
        scheduled.sets.pop_back();
        scheduled.sets.front().timeRule = {true, 16, 23 * 60, 2 * 60};
        check(match("2026-11-27T23:30:00Z") && match("2026-11-28T01:30:00Z") &&
              !match("2026-11-28T02:00:00Z"), "Overnight activation did not follow the starting weekday");
        scheduled.sets.front().timeRule = {true, 64, 90, 120};
        const auto early = match("2026-11-01T05:30:00Z", "America/New_York");
        const auto between = match("2026-11-01T06:00:00Z", "America/New_York");
        const auto late = match("2026-11-01T06:30:00Z", "America/New_York");
        check(early && between && late && early->windowKey == between->windowKey && early->windowKey == late->windowKey,
              "Repeated daylight-saving hour did not remain one continuous scheduled window");
        const auto automatic = advanceCalendarSetTime(scheduled, Instant::parse("2026-11-01T05:30:00Z"), TimeZone("America/New_York"));
        auto manual = automatic; manual.activeId.clear(); preserveManualCalendarSetChoice(automatic, manual);
        const auto inFold = advanceCalendarSetTime(manual, Instant::parse("2026-11-01T06:00:00Z"), TimeZone("America/New_York"));
        check(inFold.activeId.empty() && inFold.suppressedWindow == early->windowKey,
              "A repeated daylight-saving hour lost the user's manual override");
        scheduled.sets.front().timeRule = {true, 64, 150, 240};
        check(!match("2026-03-08T07:29:00Z", "America/New_York") &&
              match("2026-03-08T07:30:00Z", "America/New_York"),
              "A skipped daylight-saving start did not shift forward safely");
    }
    CalendarPresentation view(Date(2024, 2, 29), "UTC");
    view.setMode(CalendarMode::Month);
    auto screen = view.project({}, {});
    check(screen.month.weeks.size() == 6, "month must contain six weeks");
    check(screen.month.weeks.front().days.front().date == Date(2024, 1, 29),
          "month grid must start on Monday");
    check(screen.yearMonths.size() == 12, "year must contain twelve months");
    check(screen.anchor == Date(2024, 2, 29), "initial selected date lost");
    view.move(12);
    check(view.anchor() == Date(2025, 2, 28), "month navigation must clamp leap day");
    view.setMode(CalendarMode::Year);
    view.move(-1);
    check(view.anchor() == Date(2024, 2, 28), "year navigation must preserve the day");
    view.selectDate(Date(2026, 10, 23));
    view.setMode(CalendarMode::Week);
    screen = view.project({}, {});
    check(screen.timeline.size() == 7 && screen.timeline.front().date == Date(2026, 10, 19),
          "week must start on Monday and contain seven days");
    const auto narrow = view.project({}, {}, 650.0);
    double occupiedWidth = CalendarGrid::timeGutter;
    for (const auto& day : narrow.timeline) occupiedWidth += day.width;
    check(std::abs(occupiedWidth - 650.0) < 0.001, "The weekly timeline did not fit its supplied width");

    // Weekend marking follows ISO weekdays, independently of the first column.
    {
        CalendarPresentation weekends(Date(2026, 11, 27), "UTC");
        CalendarViewPreferences weekendOptions;
        check(weekendOptions.weekendDays == 96, "Saturday and Sunday must be the default weekend");
        weekendOptions.weekStart = 7; weekendOptions.weekendDays = 48; // Friday and Saturday.
        weekends.setViewPreferences(weekendOptions);
        const auto projected = weekends.project({}, {});
        for (const auto& day : projected.timeline)
            check(day.weekend == (day.date.weekday() == 5 || day.date.weekday() == 6), "Timeline weekend did not follow the chosen weekdays");
        for (const auto& day : projected.month.days)
            check(day.weekend == (day.date.weekday() == 5 || day.date.weekday() == 6), "Month weekend did not follow the chosen weekdays");
        for (const auto& month : projected.yearMonths)
            for (const auto& day : month.days)
                check(day.weekend == (day.date.weekday() == 5 || day.date.weekday() == 6), "Year weekend did not follow the chosen weekdays");
        weekendOptions.weekendDays = 0; weekends.setViewPreferences(weekendOptions);
        const auto none = weekends.project({}, {});
        check(std::ranges::none_of(none.month.days, [](const auto& day) { return day.weekend; }), "Empty weekend still highlighted days");
    }

    // View preferences change projections without changing the selected date.
    CalendarViewPreferences options;
    options.weekStart = 7; options.weekDays = 5; options.monthWeeks = 4;
    view.selectDate(Date(2026, 10, 22));
    view.setViewPreferences(options);
    screen = view.project({}, {});
    check(screen.timeline.size() == 5 && screen.timeline.front().date == Date(2026, 10, 18),
          "The configured week start and day count were ignored");
    check(screen.month.days.size() == 42 && screen.mainMonthDays.size() == 28 &&
          screen.mainMonthDays.front().date.weekday() == 7,
          "The main month and the six-week mini calendar did not use the configured week start");
    check(screen.mainMonthWeeks.size() == 4 && screen.mainMonthWeeks.front().weekNumber == "40",
          "A Sunday-start month must number each row using the ISO week containing its Thursday");
    {
        CalendarPresentation weeks(Date(2021, 1, 1), "UTC");
        CalendarViewPreferences numbering; numbering.weekStart = 7;
        weeks.setViewPreferences(numbering);
        const auto iso = weeks.project({}, {});
        check(iso.month.weeks[0].weekNumber == "53", "ISO year boundary lost its previous-year week");
        numbering.customWeekNumberStart = true;
        weeks.setViewPreferences(numbering);
        const auto custom = weeks.project({}, {});
        check(custom.month.weeks[0].weekNumber == "1" && custom.month.weeks[1].weekNumber == "2" &&
              custom.month.weeks[0].days[0].date == Date(2020, 12, 27),
              "Custom January 1 numbering did not use the displayed Sunday-start week");
        numbering.weekStart = 1; numbering.customWeekStartMonth = 7; numbering.customWeekStartDay = 1;
        weeks.selectDate(Date(2026, 7, 1)); weeks.setViewPreferences(numbering);
        const auto fiscal = weeks.project({}, {});
        check(fiscal.month.weeks[0].days[0].date == Date(2026, 6, 29) && fiscal.month.weeks[0].weekNumber == "1",
              "Custom July numbering did not start in the week containing the chosen date");
        weeks.selectDate(Date(2026, 6, 1));
        const auto before = weeks.project({}, {});
        check(before.month.weeks[4].weekNumber == "1" && before.month.weeks[3].weekNumber != "1",
              "Custom annual boundary did not assign the previous week to the preceding year");
        numbering.customWeekNumberStart = false; weeks.setViewPreferences(numbering);
        check(weeks.project({}, {}).month.weeks[4].weekNumber != "1", "Returning to ISO did not restore ISO numbering");
    }
    options.weekStartsOnSelectedDay = true;
    view.setViewPreferences(options);
    screen = view.project({}, {});
    check(screen.timeline.front().date == Date(2026, 10, 22), "Selected-day week start was ignored");
    view.move(1);
    check(view.anchor() == Date(2026, 10, 27), "Rolling week navigation did not use the visible day count");
    view.selectDate(Date(2026, 10, 31));
    screen = view.project({}, {});
    check(std::ranges::any_of(screen.mainMonthDays, [&](const auto& day) { return day.date == screen.anchor; }),
          "A shorter month view hid the selected date");

    CalendarWorkspace workspace("owner");
    const auto work = workspace.createCalendar("Work");
    const auto privateCalendar = workspace.createCalendar("Private");
    {
        using namespace iiCalendarIntegration;
        CalendarWorkspace items("owner");
        const auto list = items.createCalendar("Items");
        CalendarEventDraft draft; draft.calendarId = list.id; draft.title = "Hidden occurrence";
        draft.start = "2026-10-23T09:00:00Z"; draft.end = "2026-10-23T10:00:00Z";
        draft.repeat = Frequency::Daily; draft.alertMinutes = 10;
        const auto series = items.createEvent(draft);
        draft.repeat = Frequency::None;
        const auto other = items.createEvent(draft);
        const auto key = std::string("2026-10-23T09:00:00Z");
        items.setEventHidden(series.id, key, true);
        CalendarPresentation hidden(Date(2026, 10, 23), "UTC"); hidden.setMode(CalendarMode::Day);
        hidden.setHiddenItems(items.hiddenItems()); hidden.selectEvent(series.id, key);
        auto projected = hidden.project(items.calendars(), items.allEvents());
        check(!projected.selectedEvent && projected.reminders.size() >= 2 &&
              std::ranges::none_of(projected.agenda, [&](const auto& item) { return item.id == series.id && item.occurrenceStart == key; }) &&
              std::ranges::any_of(projected.agenda, [&](const auto& item) { return item.id == series.id && item.occurrenceStart != key; }) &&
              std::ranges::any_of(projected.agenda, [&](const auto& item) { return item.id == other.id; }),
              "Hiding one occurrence changed another occurrence, copy, or reminder");
        CalendarViewPreferences show; show.showHiddenItems = true; show.combineIdenticalEvents = true; hidden.setViewPreferences(show);
        projected = hidden.project(items.calendars(), items.allEvents());
        check(projected.selectedEvent && projected.selectedEvent->id == series.id && projected.selectedEvent->hidden &&
              projected.selectedEvent->copies.empty() && projected.reminders.size() >= 2 &&
              std::ranges::any_of(projected.agenda, [&](const auto& item) { return item.id == other.id && item.copies.empty(); }),
              "Showing hidden items merged them with a visible copy or lost the selected occurrence");
    }
    {
        CalendarWorkspace items("owner");
        const auto list = items.createCalendar("Badge items");
        const auto first = items.createEvent(list.id, "Same event", "2026-10-23T09:00:00Z", "2026-10-23T10:00:00Z");
        const auto second = items.createEvent(list.id, "Same event", "2026-10-23T09:00:00Z", "2026-10-23T10:00:00Z");
        items.setEventBadge(first.id, "", "👩‍💻");
        CalendarPresentation view(Date(2026, 10, 23), "UTC"); view.setEventBadges(items.eventBadges());
        CalendarViewPreferences settings; settings.combineIdenticalEvents = true; view.setViewPreferences(settings);
        auto projected = view.project(items.calendars(), items.allEvents());
        check(projected.agenda.size() == 2 && std::ranges::any_of(projected.agenda, [&](const auto& item) {
                  return item.id == first.id && item.badge == "👩‍💻" && item.displayTitle.starts_with("👩‍💻 ");
              }), "Visible badges were lost or unequal copies were grouped");
        settings.showEmojiBadges = false; view.setViewPreferences(settings);
        projected = view.project(items.calendars(), items.allEvents());
        check(projected.agenda.size() == 1 && projected.agenda.front().copies.size() == 2 && projected.agenda.front().badge.empty() &&
              items.eventBadge(first.id, "") == "👩‍💻" && items.event(second.id)->title == "Same event",
              "Hiding badge display discarded metadata or altered source items");
    }
    {
        using namespace iiCalendarIntegration;
        CalendarWorkspace sources("owner");
        const auto first = sources.createCalendar("First"); const auto second = sources.createCalendar("Second");
        auto declined = sources.createEvent(first.id, "Review", "2026-10-23T09:00:00Z", "2026-10-23T10:00:00Z");
        auto accepted = sources.createEvent(second.id, "Review", "2026-10-23T09:00:00Z", "2026-10-23T10:00:00Z");
        declined.properties["external.currentUserResponse"] = "declined";
        accepted.properties["external.currentUserResponse"] = "accepted";
        declined.alarms.push_back({Duration(600)}); accepted.alarms.push_back({Duration(600)});
        auto unknown = accepted; unknown.id = "unverified"; unknown.title = "Other attendee declined";
        unknown.properties.clear(); unknown.alarms.clear();
        Participant other; other.response = Participation::Declined; unknown.participants.push_back(other);
        const std::vector<Event> originals{declined, accepted, unknown};
        CalendarPresentation view(Date(2026, 10, 23), "UTC");
        CalendarViewPreferences settings; settings.combineIdenticalEvents = true; view.setViewPreferences(settings);
        view.selectEvent(declined.id);
        auto screen = view.project(sources.calendars(), originals);
        check(screen.agenda.size() == 2 && screen.reminders.size() == 2 && screen.selectedEvent &&
              screen.selectedEvent->id == declined.id &&
              std::ranges::any_of(screen.agenda, [](const auto& item) { return item.title == "Review" && item.copies.size() == 2; }) &&
              std::ranges::any_of(screen.agenda, [&](const auto& item) { return item.id == unknown.id; }),
              "A legacy invitation preference hid personal calendar data");
        settings.showDeclinedEvents = true; view.setViewPreferences(settings);
        screen = view.project(sources.calendars(), originals);
        check(screen.agenda.size() == 2 && screen.reminders.size() == 2 && screen.selectedEvent && screen.selectedEvent->id == declined.id &&
              std::ranges::any_of(screen.agenda, [](const auto& item) { return item.title == "Review" && item.copies.size() == 2; }),
              "Showing declined events did not restore the source before grouping");
    }
    {
        using namespace iiCalendarIntegration;
        CalendarWorkspace sources("owner");
        const auto first = sources.createCalendar("First");
        const auto second = sources.createCalendar("Second");
        auto a = sources.createEvent(first.id, "Standup", "2026-10-23T09:00:00Z", "2026-10-23T10:00:00Z");
        auto b = sources.createEvent(second.id, "Standup", "2026-10-23T09:00:00Z", "2026-10-23T10:00:00Z");
        a.location.name = b.location.name = "Office"; a.location.address = b.location.address = "One street";
        a.alarms.push_back({Duration(600)}); b.alarms.push_back({Duration(600)});
        auto otherAddress = b; otherAddress.id = "other-address"; otherAddress.location.address = "Two street"; otherAddress.alarms.clear();
        auto otherTitle = b; otherTitle.id = "other-title"; otherTitle.title = "Review"; otherTitle.alarms.clear();
        auto otherTime = b; otherTime.id = "other-time"; otherTime.alarms.clear();
        otherTime.schedule = TimedSchedule{{Instant::parse("2026-10-23T09:00:00Z"), Instant::parse("2026-10-23T10:30:00Z")}, "UTC"};
        auto task = b; task.id = "matching-task"; task.kind = EventKind::Task; task.alarms.clear();
        CalendarEventDraft dayDraft; dayDraft.calendarId = first.id; dayDraft.title = "Conference";
        dayDraft.start = "2026-10-23"; dayDraft.end = "2026-10-24"; dayDraft.allDay = true;
        auto dayA = sources.createEvent(dayDraft); dayDraft.calendarId = second.id; auto dayB = sources.createEvent(dayDraft);
        auto timedDay = dayA; timedDay.id = "timed-conference";
        timedDay.schedule = TimedSchedule{{Instant::parse("2026-10-23T00:00:00Z"), Instant::parse("2026-10-24T00:00:00Z")}, "UTC"};
        auto seriesA = a; seriesA.id = "series-a"; seriesA.title = "Repeated";
        seriesA.schedule = TimedSchedule{{Instant::parse("2026-10-23T12:00:00Z"), Instant::parse("2026-10-23T13:00:00Z")}, "UTC"};
        seriesA.recurrence.frequency = Frequency::Daily; seriesA.recurrence.count = 2; seriesA.alarms.clear();
        auto seriesB = seriesA; seriesB.id = "series-b"; seriesB.calendarId = second.id;
        const std::vector<Event> originals{a, b, otherAddress, otherTitle, otherTime, task, seriesA, seriesB, dayA, dayB, timedDay};
        CalendarPresentation combined(Date(2026, 10, 23), "UTC"); combined.setMode(CalendarMode::Day);
        CalendarViewPreferences choice; choice.combineIdenticalEvents = true; combined.setViewPreferences(choice);
        auto projected = combined.project(sources.calendars(), originals);
        const auto standups = std::ranges::count_if(projected.agenda, [](const auto& item) { return item.title == "Standup" && !item.task; });
        const auto repeatCount = std::ranges::count_if(projected.agenda, [](const auto& item) { return item.title == "Repeated"; });
        const auto merged = std::ranges::find_if(projected.agenda, [&](const auto& item) { return item.id == a.id || item.id == b.id; });
        check(standups == 3 && repeatCount == 2 && merged != projected.agenda.end() && merged->copies.size() == 2 &&
              merged->displayTitle.find("2") != std::string::npos,
              "Identical event occurrences were not grouped without combining distinct locations, times or recurrences");
        check(std::ranges::count_if(projected.agenda, [](const auto& item) { return item.title == "Conference"; }) == 2 &&
              projected.timeline.front().allDayEvents.size() == 1 && projected.timeline.front().allDayEvents.front().copies.size() == 2,
              "All-day copies did not group independently of a timed occurrence with the same absolute range");
        check(projected.reminders.size() == 2 && std::ranges::any_of(projected.agenda, [](const auto& item) { return item.id == "matching-task"; }),
              "Combining events changed reminders or merged a task");
        combined.selectEvent(b.id);
        projected = combined.project(sources.calendars(), originals);
        check(projected.selectedEvent && projected.selectedEvent->id == b.id && projected.selectedEvent->copies.size() == 2,
              "Selecting a grouped source did not preserve the chosen occurrence");
        combined.setCalendarSet(CalendarSet{"one", "One", {first.id}});
        projected = combined.project(sources.calendars(), originals);
        check(projected.selectedEvent == std::nullopt && projected.reminders.size() == 2 &&
              std::ranges::any_of(projected.agenda, [&](const auto& item) { return item.id == a.id && item.copies.empty(); }),
              "A set included a hidden duplicate or discarded its reminder");
        combined.setCalendarSet(std::nullopt); choice.combineIdenticalEvents = false; combined.setViewPreferences(choice);
        projected = combined.project(sources.calendars(), originals);
        check(std::ranges::count_if(projected.agenda, [](const auto& item) { return item.title == "Standup" && !item.task; }) == 4 &&
              originals.front() == a && originals[1] == b, "Turning off grouping did not restore independent source items");
    }
    {
        CalendarWorkspace sources("owner");
        const auto workSetCalendar = sources.createCalendar("Work");
        const auto personal = sources.createCalendar("Personal");
        const auto workEvent = sources.createEvent(workSetCalendar.id, "Work event", "2026-10-23T09:00:00Z", "2026-10-23T10:00:00Z");
        const auto personalEvent = sources.createEvent(personal.id, "Personal event", "2026-10-23T10:00:00Z", "2026-10-23T11:00:00Z");
        CalendarEventDraft alarm; alarm.calendarId = personal.id; alarm.title = personalEvent.title;
        alarm.start = "2026-10-23T10:00:00Z"; alarm.end = "2026-10-23T11:00:00Z"; alarm.alertMinutes = 10;
        sources.updateEvent(personalEvent.id, alarm);
        CalendarEventDraft taskDraft; taskDraft.calendarId = personal.id; taskDraft.title = "Personal task";
        taskDraft.start = "2026-10-23T11:00:00Z"; taskDraft.end = "2026-10-23T12:00:00Z"; taskDraft.task = true;
        const auto personalTask = sources.createEvent(taskDraft);
        CalendarPresentation scoped(Date(2026, 10, 23), "UTC");
        CalendarSet set{"set-1", "Work", {workSetCalendar.id}, {{"", personal.id, "Personal"}}};
        scoped.setCalendarSet(set);
        const auto selected = scoped.project(sources.calendars(), sources.allEvents());
        const auto present = [&](const std::string& id) {
            return std::ranges::any_of(selected.agenda, [&](const auto& item) { return item.id == id; });
        };
        check(present(workEvent.id) && !present(personalEvent.id) && present(personalTask.id),
              "Calendar set did not filter calendar and task-list identities independently");
        check(std::ranges::any_of(selected.reminders, [&](const auto& item) { return item.title == personalEvent.title; }),
              "A display-only set suppressed a hidden event reminder");
        scoped.setCalendarSet(std::nullopt);
        check(scoped.project(sources.calendars(), sources.allEvents()).agenda.size() == 3 && sources.allEvents().size() == 3,
              "Clearing a calendar set changed source data or failed to restore visibility");
    }
    const auto meeting = workspace.createEvent(work.id, "Meeting", "2026-10-22T23:30:00Z", "2026-10-23T01:00:00Z");
    const auto overlap = workspace.createEvent(privateCalendar.id, "Overlap", "2026-10-23T00:00:00Z", "2026-10-23T00:30:00Z");
    const auto overnight = workspace.createEvent(work.id, "Overnight", "2026-10-23T14:30:00Z", "2026-10-23T16:00:00Z");
    CalendarEventDraft allDayDraft;
    allDayDraft.calendarId=work.id;allDayDraft.title="All day";allDayDraft.start="2026-10-23";
    allDayDraft.end="2026-10-24";allDayDraft.zone="Asia/Seoul";allDayDraft.allDay=true;
    const auto allDay=workspace.createEvent(allDayDraft);
    auto events = workspace.events(work.id);
    const auto other = workspace.events(privateCalendar.id);
    events.insert(events.end(), other.begin(), other.end());
    {
        CalendarWorkspace palette("owner");
        const auto red = palette.createCalendar("Red calendar", calendarColorIndex("red"));
        const auto item = palette.createEvent(red.id, "Red event", "2026-10-23T10:00:00Z", "2026-10-23T11:00:00Z");
        CalendarPresentation colorView(Date(2026, 10, 23), "UTC"); colorView.setMode(CalendarMode::Day);
        const auto colored = colorView.project(palette.calendars(), palette.allEvents());
        bool eventColored = false;
        for (const auto& lane : colored.timeline.front().lanes) for (const auto& segment : lane.segments)
            if (segment.eventId == item.id && segment.color == calendarColorIndex("red")) eventColored = true;
        check(colored.calendars.front().color == calendarColorIndex("red") && eventColored,
              "A calendar's stored color did not reach its events");
    }

    // The same stored instant projects into the chosen zone; restoring the
    // host's zone keeps the user's selected date and the original event data.
    CalendarPresentation zoneDisplay(Date(2026, 10, 23), "Asia/Seoul");
    zoneDisplay.setMode(CalendarMode::Day);
    zoneDisplay.setDisplayTimeZone("UTC", iiCalendarIntegration::Instant::parse("2026-10-23T12:00:00Z"));
    const auto utcScreen = zoneDisplay.project(workspace.calendars(), events);
    bool utcMeeting = false;
    for (const auto& lane : utcScreen.timeline.front().lanes)
        for (const auto& segment : lane.segments)
            if (segment.eventId == meeting.id) utcMeeting = segment.startMinute == 0 && segment.endMinute == 60;
    check(utcMeeting && utcScreen.zone == "UTC" && zoneDisplay.anchor() == Date(2026, 10, 23),
          "Time-zone override did not change the projection of an absolute event");
    zoneDisplay.setDisplayTimeZone("", iiCalendarIntegration::Instant::parse("2026-10-23T12:00:00Z"));
    check(zoneDisplay.project(workspace.calendars(), events).zone == "Asia/Seoul" &&
          workspace.event(meeting.id)->schedule == meeting.schedule, "Restoring the host zone changed event data");

    CalendarPresentation seoul(Date(2026, 10, 23), "Asia/Seoul");
    seoul.setMode(CalendarMode::Day);
    seoul.selectEvent(meeting.id);
    screen = seoul.project(workspace.calendars(), events);
    check(screen.timeline.size() == 1, "day mode must contain one day");
    check(screen.timeline[0].allDayEvents.size() == 1 && screen.timeline[0].allDayEvents[0].id == allDay.id,
          "all-day events must use the separate all-day row");
    check(screen.timeline[0].lanes.size() == 2, "overlapping events need separate lanes");
    bool foundMeeting = false, foundOverlap = false, foundOvernight = false;
    for (const auto& lane : screen.timeline[0].lanes) {
        for (const auto& segment : lane.segments) {
            if (segment.eventId == meeting.id) {
                foundMeeting = segment.startMinute == 510 && segment.endMinute == 600;
            }
            if (segment.eventId == overlap.id) foundOverlap = true;
            if (segment.eventId == overnight.id) foundOvernight = segment.startMinute == 1410 && segment.endMinute == 1440;
        }
    }
    check(foundMeeting && foundOverlap && foundOvernight, "events must use local time and clip at midnight");
    const auto scaled = seoul.project(workspace.calendars(), events, CalendarGrid::width, 40.0);
    bool meetingScaled = false;
    for (const auto& lane : scaled.timeline[0].lanes)
        for (const auto& segment : lane.segments)
            if (segment.eventId == meeting.id) meetingScaled = std::abs(segment.height - 60.0) < 0.001;
    check(meetingScaled, "timeline event geometry did not use the supplied hour height");
    CalendarWorkspace pastWorkspace("owner");
    const auto pastCalendar = pastWorkspace.createCalendar("Past");
    const auto spanning = pastWorkspace.createEvent(pastCalendar.id, "Spanning", "2026-10-22T23:00:00Z", "2026-10-23T02:00:00Z");
    const auto midnight = pastWorkspace.createEvent(pastCalendar.id, "Ends at midnight", "2026-10-22T23:00:00Z", "2026-10-23T00:00:00Z");
    CalendarEventDraft spanningAllDay;
    spanningAllDay.calendarId = pastCalendar.id; spanningAllDay.title = "Spanning all day";
    spanningAllDay.start = "2026-10-22"; spanningAllDay.end = "2026-10-24"; spanningAllDay.allDay = true;
    const auto pastAllDay = pastWorkspace.createEvent(spanningAllDay);
    CalendarPresentation pastView(Date(2026, 10, 23), "UTC");
    CalendarViewPreferences pastPreferences; pastPreferences.dimPastDays = true;
    pastView.setViewPreferences(pastPreferences);
    const auto pastScreen = pastView.project(pastWorkspace.calendars(), pastWorkspace.allEvents());
    for (const auto& day : pastScreen.timeline) if (day.date == Date(2026, 10, 22) || day.date == Date(2026, 10, 23)) {
        const bool shouldDim = day.date == Date(2026, 10, 22);
        bool seenTimed = false, seenAllDay = false;
        for (const auto& lane : day.lanes) for (const auto& segment : lane.segments)
            if (segment.eventId == spanning.id) { seenTimed = true; check(segment.dimmed == shouldDim, "timed item dimming ignored its displayed date"); }
        for (const auto& item : day.allDayEvents)
            if (item.id == pastAllDay.id) { seenAllDay = true; check(item.dimmed == shouldDim, "all-day item dimming ignored its displayed date"); }
        check(seenTimed && seenAllDay, "spanning events did not appear on both dates");
    }
    for (const auto& day : pastScreen.month.days) if (day.date == Date(2026, 10, 22) || day.date == Date(2026, 10, 23))
        for (const auto& item : day.events)
            if (item.id == spanning.id) check(item.dimmed == (day.date == Date(2026, 10, 22)), "month item dimming ignored its displayed date");
    pastPreferences.dimPastDays = false; pastView.setViewPreferences(pastPreferences);
    const auto normalScreen = pastView.project(pastWorkspace.calendars(), pastWorkspace.allEvents());
    for (const auto& day : normalScreen.timeline) for (const auto& lane : day.lanes) for (const auto& segment : lane.segments)
        if (segment.eventId == spanning.id) check(!segment.dimmed, "past events stayed dimmed after the option was disabled");
    pastPreferences.multiDayInAllDayArea = true; pastView.setViewPreferences(pastPreferences);
    const auto allDayScreen = pastView.project(pastWorkspace.calendars(), pastWorkspace.allEvents());
    for (const auto& day : allDayScreen.timeline) if (day.date == Date(2026, 10, 22) || day.date == Date(2026, 10, 23)) {
        bool found = false;
        for (const auto& item : day.allDayEvents) if (item.id == spanning.id) {
            found = true;
            check(!item.allDay && item.title.find("23:00") != std::string::npos && item.title.find("02:00") != std::string::npos,
                  "a timed multi-day item was presented as a real all-day item or lost its time");
        }
        check(found, "multi-day timed event was not shown in each day's all-day area");
        for (const auto& lane : day.lanes) for (const auto& segment : lane.segments)
            check(segment.eventId != spanning.id, "a multi-day event was duplicated in the time grid");
    }
    for (const auto& day : allDayScreen.timeline) {
        for (const auto& item : day.allDayEvents)
            check(item.id != midnight.id, "an exclusive midnight end was incorrectly treated as another date");
    }
    options = {}; options.showEventEndTimes = false; options.agendaDays = 7;
    const auto later = workspace.createEvent(work.id, "Later", "2026-11-12T09:00:00Z", "2026-11-12T10:00:00Z");
    events.push_back(later);
    seoul.setViewPreferences(options);
    screen = seoul.project(workspace.calendars(), events);
    const auto agendaMeeting = std::ranges::find_if(screen.agenda, [&](const auto& item) { return item.id == meeting.id; });
    check(agendaMeeting != screen.agenda.end() && agendaMeeting->agendaDetail.find("10:00") == std::string::npos &&
          agendaMeeting->end.find("10:00") != std::string::npos,
          "Hiding end times must affect the list but preserve inspector data");
    check(std::ranges::none_of(screen.agenda, [&](const auto& item) { return item.id == later.id; }),
          "The agenda included an event beyond its configured range");
    seoul.setViewPreferences({});
    check(screen.selectedEvent && screen.selectedEvent->id == meeting.id, "selected event missing");
    seoul.setCalendarVisible(work.id, false);
    screen = seoul.project(workspace.calendars(), events);
    check(!screen.selectedEvent, "hidden event must not remain in the inspector");
    check(std::none_of(screen.agenda.begin(), screen.agenda.end(), [&](const auto& item) {
        return item.calendarId == work.id;
    }), "hidden calendar leaked into agenda");
    seoul.setCalendarVisible(work.id, true);
    seoul.selectDate(Date(2026, 10, 24));
    screen = seoul.project(workspace.calendars(), events);
    bool continued = false;
    for (const auto& lane : screen.timeline[0].lanes)
        for (const auto& segment : lane.segments)
            if (segment.eventId == overnight.id) continued = segment.startMinute == 0 && segment.endMinute == 60;
    check(continued, "overnight event must continue on the next day");
    seoul.goToToday(Date(2026, 11, 1));
    check(seoul.anchor() == Date(2026, 11, 1), "today must use the supplied clock date");

    // A repeating local task keeps its event ID while each day has a distinct occurrence.
    CalendarEventDraft task;
    task.calendarId = work.id;
    task.title = "Weekly review";
    task.start = "2026-10-16 14:00";
    task.end = "2026-10-16 15:00";
    task.zone = "Asia/Seoul";
    task.task = true;
    task.repeat = iiCalendarIntegration::Frequency::Weekly;
    task.alertMinutes = 10;
    task.tags = std::vector<std::string>{"review", "personal"};
    const auto saved = workspace.createEvent(task);
    check(saved.tags.size() == 2 && saved.participants.empty(), "Personal tags must be saved without participants");
    CalendarPresentation repeating(Date(2026, 10, 23), task.zone);
    auto projected = repeating.project(workspace.calendars(), {saved});
    check(projected.tasksToday.size() == 1 && projected.tasksToday[0].id == saved.id,
          "Recurring task must appear in the due-today checklist");
    check(!projected.reminders.empty() && projected.reminders.front().due == iiCalendarIntegration::Instant::parse("2026-10-23T04:50:00Z"),
          "Reminder must use the projected occurrence's start and lead");
    check(projected.tasksToday[0].occurrenceStart == "2026-10-23T05:00:00Z", "Occurrence identity must be stable");
    repeating.selectEvent(saved.id, projected.tasksToday[0].occurrenceStart);
    repeating.setMode(CalendarMode::Year);
    repeating.move(1);
    const auto inspected = repeating.project(workspace.calendars(), {saved});
    check(inspected.selectedEvent && inspected.selectedEvent->start == "2026-10-23 14:00",
          "Date movement must preserve the selected occurrence");
    const auto done = workspace.setTaskCompleted(saved.id, true);
    projected = repeating.project(workspace.calendars(), {done});
    check(projected.tasksToday[0].completed && projected.reminders.empty(),
          "Completed task must remain available to undo and stop matching alerts");
    options = {}; options.showCompletedTasks = false; options.showTasksInCalendar = false;
    repeating.setViewPreferences(options);
    projected = repeating.project(workspace.calendars(), {done});
    check(projected.tasksToday.empty() && projected.agenda.empty(), "Completed task remained visible");
    repeating.setMode(CalendarMode::Day); repeating.selectDate(Date(2026, 10, 23));
    projected = repeating.project(workspace.calendars(), {saved});
    check(!projected.reminders.empty() && projected.tasksToday.size() == 1 && std::ranges::none_of(projected.timeline[0].lanes, [](const auto& lane) {
        return std::ranges::any_of(lane.segments, [](const auto& segment) { return !segment.gap; });
    }), "Hiding tasks from the calendar affected reminders or the task list, or left a timeline event");
    {
        using namespace iiCalendarIntegration;
        CalendarWorkspace personal("owner"); const auto calendar = personal.createCalendar("Personal");
        CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Deadline"; draft.task = true;
        draft.start = "2026-10-01T09:00:00Z"; draft.end = "2026-10-01T10:00:00Z";
        draft.deadline = "2026-12-15T18:00:00Z";
        const auto one = personal.createEvent(draft);
        draft.title = "Repeated deadline"; draft.repeat = Frequency::Weekly; draft.repeatInterval = 2;
        const auto series = personal.createEvent(draft);
        CalendarPresentation approaching(Date(2026, 12, 1), "UTC");
        const auto upcoming = approaching.project(personal.calendars(), {one, series});
        check(std::ranges::any_of(upcoming.taskListItems, [&](const auto& item) { return item.id == one.id; }) &&
              std::ranges::any_of(upcoming.taskListItems, [&](const auto& item) {
                  return item.id == series.id && item.occurrenceStart == "2026-10-01T09:00:00Z";
              }) && std::ranges::any_of(upcoming.agendaGroups, [&](const auto& group) {
                  return group.id == "2026-12-15" && std::ranges::any_of(group.items, [&](const auto& item) { return item.id == one.id; });
              }), "A future deadline disappeared after the scheduled interval passed");
        CalendarPresentation dueToday(Date(2026, 12, 15), "UTC");
        auto due = dueToday.project(personal.calendars(), {one, series});
        check(due.tasksToday.size() == 2, "Past scheduled tasks due today disappeared from the checklist");
        CalendarPresentation afterDeadline(Date(2026, 12, 16), "UTC");
        const auto overdue = afterDeadline.project(personal.calendars(), {one});
        check(overdue.tasksToday.size() == 1 && overdue.tasksToday.front().id == one.id &&
              overdue.tasksToday.front().dueLabel.find("Overdue") != std::string::npos,
              "An unfinished one-off task disappeared after its deadline");
        const auto repeatingOverdue = afterDeadline.project(personal.calendars(), {one, series});
        check(std::ranges::any_of(repeatingOverdue.tasksToday, [&](const auto& item) {
            return item.id == series.id && item.occurrenceStart == "2026-10-01T09:00:00Z" &&
                   item.dueLabel.find("Overdue") != std::string::npos;
        }), "An unfinished repeating occurrence disappeared after its deadline");
        personal.setEventHidden(series.id, "2026-10-01T09:00:00Z", true);
        afterDeadline.setHiddenItems(personal.hiddenItems());
        check(std::ranges::none_of(afterDeadline.project(personal.calendars(), {series}).tasksToday,
                                   [&](const auto& item) { return item.id == series.id; }),
              "A hidden overdue occurrence remained visible");
        personal.setEventHidden(series.id, "2026-10-01T09:00:00Z", false);
        afterDeadline.setHiddenItems(personal.hiddenItems());
        auto completedOne = one; completedOne.status = EventStatus::Completed; completedOne.percentComplete = 100;
        check(afterDeadline.project(personal.calendars(), {completedOne}).tasksToday.empty(),
              "A completed past task was marked overdue");
        CalendarPresentation nextDue(Date(2026, 12, 29), "UTC");
        due = nextDue.project(personal.calendars(), {one, series});
        const auto repeated = std::ranges::find_if(due.tasksToday, [&](const auto& item) {
            return item.id == series.id && item.occurrenceStart == "2026-10-15T09:00:00Z";
        });
        check(repeated != due.tasksToday.end() &&
              repeated->dueLabel == "18:00", "A repeating deadline lost its scheduled occurrence");
        const auto completed = personal.setTaskOccurrenceCompleted(series.id, Instant::parse("2026-10-15T09:00:00Z"),
            true, Instant::parse("2026-12-29T10:00:00Z"), series.revision);
        check(completed.due == Instant::parse("2026-12-29T18:00:00Z"), "Completion detached an incorrect deadline");
        due = nextDue.project(personal.calendars(), personal.allEvents());
        check(std::ranges::count_if(due.tasksToday, [&](const auto& item) { return item.id == completed.id && item.completed; }) == 1 &&
              std::ranges::none_of(due.tasksToday, [&](const auto& item) { return item.id == series.id && item.occurrenceStart == "2026-10-15T09:00:00Z"; }),
              "Completing one occurrence duplicated or lost its deadline");
        const auto currentSeries = personal.event(series.id); check(currentSeries.has_value(), "Series was lost");
        const auto older = personal.setTaskOccurrenceCompleted(series.id, Instant::parse("2026-10-01T09:00:00Z"),
            true, Instant::parse("2026-12-29T11:00:00Z"), currentSeries->revision);
        due = nextDue.project(personal.calendars(), personal.allEvents());
        check(std::ranges::none_of(due.tasksToday, [&](const auto& item) {
            return item.id == series.id && item.occurrenceStart == "2026-10-01T09:00:00Z";
        }) && older.due == Instant::parse("2026-12-15T18:00:00Z"),
              "Completing an overdue occurrence did not retire its backlog entry");
    }
    {
        using namespace iiCalendarIntegration;
        CalendarWorkspace personal("owner"); const auto calendar = personal.createCalendar("DST");
        CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Weekly"; draft.task = true;
        draft.zone = "America/New_York"; draft.start = "2026-03-01 09:00"; draft.end = "2026-03-01 10:00";
        draft.deadline = "2026-03-08 09:00"; draft.repeat = Frequency::Weekly;
        const auto series = personal.createEvent(draft);
        CalendarPresentation view(Date(2026, 3, 15), draft.zone);
        const auto screen = view.project(personal.calendars(), {series});
        const auto occurrence = std::ranges::find_if(screen.tasksToday, [&](const auto& item) {
            return item.id == series.id && item.occurrenceStart == "2026-03-08T13:00:00Z";
        });
        check(occurrence != screen.tasksToday.end() && occurrence->taskDue == Instant::parse("2026-03-15T13:00:00Z") &&
              occurrence->dueLabel == "09:00", "A recurring deadline shifted its wall-clock time at daylight saving");
        const auto done = personal.setTaskOccurrenceCompleted(series.id, Instant::parse("2026-03-08T13:00:00Z"),
            true, Instant::parse("2026-03-15T12:00:00Z"), series.revision);
        check(done.due == Instant::parse("2026-03-15T13:00:00Z"), "A detached task changed its daylight-saving deadline");
    }
}
