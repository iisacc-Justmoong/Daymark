#include "CalendarIcs.h"
#include <stdexcept>
#include <string>
#include <filesystem>
using namespace iiCalendarIntegration;
static void check(bool value, const char *message) {
    if (!value)
        throw std::runtime_error(message);
}
template <class F> static void rejects(F action) {
    try {
        action();
    } catch (const std::exception &) {
        return;
    }
    throw std::runtime_error("Unsupported ICS was accepted");
}
int main(int argc, char **argv) {
    if (argc != 2)
        throw std::runtime_error("Fixture root required");
    const std::string file =
        "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//Fixture//EN\r\n"
        "BEGIN:VEVENT\r\nUID:weekly@example.test\r\nDTSTAMP:20261101T120000Z\r\n"
        "DTSTART;TZID=America/New_York:20261101T090000\r\nDTEND;TZID=America/New_York:20261101T100000\r\n"
        "SUMMARY:Planning\\, writing\r\nDESCRIPTION:First line\\nsecond line\r\n"
        "CATEGORIES:work,personal\r\nPRIORITY:2\r\nURL:https://example.test/notes\r\n"
        "RRULE:FREQ=WEEKLY;INTERVAL=2;COUNT=5;BYDAY=SU\r\n"
        "EXDATE;TZID=America/New_York:20261115T090000\r\n"
        "BEGIN:VALARM\r\nACTION:DISPLAY\r\nTRIGGER:-PT15M\r\nDESCRIPTION:Reminder\r\nEND:VALARM\r\nEND:VEVENT\r\n"
        "BEGIN:VEVENT\r\nUID:holiday@example.test\r\nDTSTAMP:20261101T120000Z\r\n"
        "DTSTART;VALUE=DATE:20261225\r\nDTEND;VALUE=DATE:20261227\r\nSUMMARY:Holiday\r\nEND:VEVENT\r\n"
        "BEGIN:VTODO\r\nUID:task@example.test\r\nDTSTAMP:20261101T120000Z\r\n"
        "DTSTART:20261201T090000Z\r\nDUE:20261202T180000Z\r\nSUMMARY:Write\r\nSTATUS:IN-PROCESS\r\nPERCENT-COMPLETE:"
        "35\r\nEND:VTODO\r\nEND:VCALENDAR\r\n";
    std::vector<Event> events;
    try {
        events = parseCalendarIcs(file, "Asia/Seoul");
    } catch (const std::exception &e) {
        throw std::runtime_error(std::string("Initial fixture: ") + e.what());
    }
    check(events.size() == 3, "ICS item count");
    check(events[0].title == "Planning, writing" && events[0].description == "First line\nsecond line" &&
              events[0].priority == 2 && events[0].tags.size() == 2 && events[0].alarms.size() == 1,
          "ICS metadata");
    check(events[0].zone() == "America/New_York" && events[0].recurrence.frequency == Frequency::Weekly &&
              events[0].recurrence.interval == 2 && events[0].recurrence.count == 5 &&
              events[0].recurrence.excluded.size() == 1,
          "ICS recurrence");
    check(std::get<AllDaySchedule>(events[1].schedule).end == Date::parse("2026-12-27"), "ICS exclusive all-day end");
    check(events[2].kind == EventKind::Task && events[2].percentComplete == 35 &&
              events[2].due == Instant::parse("2026-12-02T18:00:00Z"),
          "ICS task");
    const auto encoded = writeCalendarIcs(events, Instant::parse("2026-11-30T00:00:00Z"));
    check(encoded.find("BEGIN:VTIMEZONE") != std::string::npos &&
              encoded.find("TZID:America/New_York") != std::string::npos,
          "Missing VTIMEZONE");
    std::vector<Event> again;
    try {
        again = parseCalendarIcs(encoded, "Asia/Seoul");
    } catch (const std::exception &e) {
        throw std::runtime_error(std::string("Round trip: ") + e.what());
    }
    check(again.size() == events.size() && again[0].schedule == events[0].schedule &&
              again[0].recurrence == events[0].recurrence && again[0].alarms == events[0].alarms &&
              again[1].schedule == events[1].schedule && again[2].due == events[2].due &&
              again[2].percentComplete == events[2].percentComplete,
          "ICS round trip lost data");
    auto detailed = events[2];
    detailed.schedule =
        TimedSchedule{{Instant::parse("2026-12-01T09:00:00Z"), Instant::parse("2026-12-01T10:00:00Z")}, "UTC"};
    detailed.status = EventStatus::Completed;
    detailed.percentComplete = 100;
    detailed.completed = Instant::parse("2026-12-02T17:59:00.125Z");
    detailed.properties["daymark.task.progressBeforeCompletion"] = "35";
    detailed.attachments.push_back({.id = "linked-work", .name = "Canvas", .uri = "https://example.test/canvas"});
    const auto preserved =
        parseCalendarIcs(writeCalendarIcs({detailed}, Instant::parse("2026-11-30T00:00:00Z")), "UTC").front();
    check(preserved.schedule == detailed.schedule && preserved.due == detailed.due &&
              preserved.completed == detailed.completed &&
              preserved.properties.at("daymark.task.progressBeforeCompletion") == "35" &&
              preserved.attachments == detailed.attachments,
          "Daymark task details were not preserved in ICS extensions");
    rejects([&] { (void)parseCalendarIcs("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nBEGIN:VEVENT\r\n", "UTC"); });
    auto unsupported = file;
    const auto at = unsupported.find("SUMMARY:Holiday");
    unsupported.insert(at, "RECURRENCE-ID:20261225T000000Z\r\n");
    rejects([&] { (void)parseCalendarIcs(unsupported, "UTC"); });
    auto unknownProperty = file;
    unknownProperty.insert(unknownProperty.find("SUMMARY:Holiday"), "X-UNSUPPORTED-DATA:keep-me\r\n");
    rejects([&] { (void)parseCalendarIcs(unknownProperty, "UTC"); });
    auto unknownZone = file;
    const auto zoneName = unknownZone.find("America/New_York");
    unknownZone.replace(zoneName, std::string("America/New_York").size(), "Unknown/Zone");
    rejects([&] { (void)parseCalendarIcs(unknownZone, "UTC"); });
    rejects([&] { (void)parseCalendarIcs(std::string(16 * 1024 * 1024 + 1, 'x'), "UTC"); });
    auto yearly = file;
    const auto ruleAt = yearly.find("FREQ=WEEKLY;INTERVAL=2;COUNT=5;BYDAY=SU");
    yearly.replace(ruleAt, std::string("FREQ=WEEKLY;INTERVAL=2;COUNT=5;BYDAY=SU").size(), "FREQ=YEARLY;BYDAY=1SU");
    rejects([&] { (void)parseCalendarIcs(yearly, "UTC"); });
    auto fold = events;
    const TimeZone ny("America/New_York");
    const auto later = ny.resolve({Date::parse("2026-11-01"), Time::parse("01:30:00")}, AmbiguousTime::Later);
    fold[0].schedule = TimedSchedule{{later, later + Duration(3600)}, "America/New_York"};
    rejects([&] { (void)writeCalendarIcs(fold, Instant::parse("2026-11-30T00:00:00Z")); });
    auto injection = events;
    injection[0].title = std::string(80, 'a') + "\n악기, test";
    check(parseCalendarIcs(writeCalendarIcs(injection, Instant::parse("2026-11-30T00:00:00Z")), "UTC")[0].title ==
              injection[0].title,
          "Unicode line folding or escaping failed");
    auto folded = file;
    const auto title = folded.find("SUMMARY:Holiday");
    folded.replace(title, std::string("SUMMARY:Holiday").size(), std::string("SUMMARY:") + "한글");
    folded.insert(title + std::string("SUMMARY:").size() + 1, "\r\n ");
    check(parseCalendarIcs(folded, "UTC")[1].title == "한글", "A folded UTF-8 character was not reconstructed");
    const auto root = std::filesystem::path(argv[1]);
    std::filesystem::path dir;
    for (int i = 0; i < 100; ++i) {
        dir = root / ("daymark-ics-test-" + std::to_string(i));
        if (std::filesystem::create_directory(dir))
            break;
        dir.clear();
    }
    if (dir.empty())
        throw std::runtime_error("Could not create fixture directory");
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::error_code e;
            std::filesystem::remove_all(path, e);
        }
    } cleanup{dir};
    const auto path = std::filesystem::absolute(dir / "calendar.ics");
    writeCalendarIcsFile(path, encoded);
    check(readCalendarIcsFile(path) == encoded, "ICS file round trip");
    rejects([&] { writeCalendarIcsFile(path, "replacement"); });
    check(readCalendarIcsFile(path) == encoded, "Existing ICS file was replaced");
    rejects([&] { writeCalendarIcsFile("relative.ics", encoded); });
}
