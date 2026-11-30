#pragma once

#include "CalendarWorkspace.h"
#include <iiCalendarIntegration>
#include <map>
#include <optional>
#include <string>
#include <vector>

enum class CalendarMode { Day, Week, Month, Year };

// Logical geometry shared by the C++ time projection and the LVUI canvas.
namespace CalendarGrid {
inline constexpr double width = 810.0;
inline constexpr double timeGutter = 48.0;
inline constexpr double hourHeight = 64.0;
inline constexpr double firstHour = 8.0;
inline constexpr double dayHeight = 24 * hourHeight;
}

[[nodiscard]] std::string calendarDateLabel(iiCalendarIntegration::Date date, bool shortLabel = false);
[[nodiscard]] std::string calendarTimeLabel(iiCalendarIntegration::Time time);
[[nodiscard]] std::string calendarOffsetLabel(int seconds, bool compact = false);

// An exact, independently selectable occurrence. The containing presentation
// owns these values; changing the display never writes to the source calendar.
struct CalendarEventCopy final {
    std::string key, id, calendarId, calendar, occurrenceStart;
    bool operator==(const CalendarEventCopy&) const = default;
};

// An item preserves its event ID while identifying a particular recurrence.
struct CalendarDisplayItem final {
    std::string id, calendarId, calendar, title, time, start, end, location, notes;
    std::string key, occurrenceStart, agendaDetail, dateLabel, durationLabel, dueLabel;
    int color = 0;
    bool selected = false, allDay = false, task = false, completed = false, dimmed = false, hidden = false;
    // Sort on the occurrence's actual due instant, never on the displayed label.
    std::optional<iiCalendarIntegration::Instant> taskDue;
    // The projected occurrence, including recurrence expansion, not a guessed base duration.
    std::optional<iiCalendarIntegration::TimeRange> occurrenceRange;
    std::string displayTitle, badge;
    std::vector<CalendarEventCopy> copies;
    bool combined = false;
    bool operator==(const CalendarDisplayItem&) const = default;
};

// The agenda uses the display time zone to group upcoming items by day.
struct CalendarAgendaGroup final {
    std::string id, title;
    std::vector<CalendarDisplayItem> items;
    bool operator==(const CalendarAgendaGroup&) const = default;
};

struct CalendarDayCell final {
    iiCalendarIntegration::Date date;
    std::string id, label;
    bool inPeriod = false, today = false, selected = false;
    std::vector<CalendarDisplayItem> events;
    std::string more;
    bool weekend = false;
    bool operator==(const CalendarDayCell&) const = default;
};

struct CalendarWeekRow final {
    std::string id;
    std::vector<CalendarDayCell> days;
    std::string weekNumber;
    bool operator==(const CalendarWeekRow&) const = default;
};

struct CalendarMonthGrid final {
    std::string id, title, monthName;
    std::vector<CalendarWeekRow> weeks;
    std::vector<CalendarDayCell> days;
    bool operator==(const CalendarMonthGrid&) const = default;
};

// One non-overlapping portion of a day lane: an event, empty space, or a
// selectable availability candidate. The presentation owns all text and IDs.
struct CalendarTimeSegment final {
    std::string id, eventId, title, time;
    int startMinute = 0, endMinute = 0, color = 0;
    double height = 0;
    bool gap = true, selected = false;
    std::string occurrenceStart;
    bool candidate = false;
    std::string accessibility;
    // The containing day, not the event's original start, controls dimming.
    bool dimmed = false;
    // A grouped occurrence cannot be dragged without first choosing a source.
    bool combined = false, hidden = false;
    std::string badge;
    bool operator==(const CalendarTimeSegment&) const = default;
};

struct CalendarLane final {
    std::string id;
    std::vector<CalendarTimeSegment> segments;
    double width = 0;
    bool operator==(const CalendarLane&) const = default;
};

struct CalendarTimelineDay final {
    iiCalendarIntegration::Date date;
    std::string id, weekday, number;
    bool today = false, selected = false;
    std::vector<CalendarLane> lanes;
    double width = 0;
    std::vector<CalendarDisplayItem> allDayEvents;
    bool weekend = false;
    bool operator==(const CalendarTimelineDay&) const = default;
};

struct CalendarVisibilityRow final {
    std::string id, name;
    int color = 0;
    bool visible = true;
    bool operator==(const CalendarVisibilityRow&) const = default;
};

// Reminder trigger attached to a concrete occurrence in the live workspace.
struct CalendarReminder final {
    iiCalendarIntegration::Instant due;
    std::string title;
};

struct CalendarScreen final {
    CalendarMode mode = CalendarMode::Week;
    iiCalendarIntegration::Date anchor;
    std::string heading, zone;
    CalendarMonthGrid month;
    // The mini calendar keeps six weeks; the main view can show fewer.
    std::vector<CalendarDayCell> mainMonthDays;
    std::vector<CalendarWeekRow> mainMonthWeeks;
    std::vector<CalendarMonthGrid> yearMonths;
    std::vector<CalendarTimelineDay> timeline;
    std::vector<CalendarVisibilityRow> calendars;
    std::vector<CalendarDisplayItem> agenda;
    std::vector<CalendarAgendaGroup> agendaGroups;
    std::vector<CalendarDisplayItem> tasksToday;
    // All visible upcoming task occurrences, used when the list grouping is on.
    std::vector<CalendarDisplayItem> taskListItems;
    std::vector<CalendarReminder> reminders;
    std::optional<CalendarDisplayItem> selectedEvent;
};

// The presentation model owns navigation and visibility, not storage or account identity.
class CalendarPresentation final {
public:
    CalendarPresentation(iiCalendarIntegration::Date today, std::string timeZone);
    // Replace validated display-only choices without changing selected data.
    void setViewPreferences(const CalendarViewPreferences& preferences);
    // Resolve an override against the zone supplied by the host. Recompute the
    // current-day marker at the supplied instant, preserving navigation and data.
    void setDisplayTimeZone(const std::string& overrideZone, iiCalendarIntegration::Instant now);
    void setMode(CalendarMode mode);
    void selectDate(iiCalendarIntegration::Date date);
    void goToToday(iiCalendarIntegration::Date today);
    void move(int amount);
    void setCalendarVisible(const std::string& id, bool visible);
    // Apply an optional, already validated set as a display-only filter.
    void setCalendarSet(std::optional<CalendarSet> set);
    // Replace local display-only identities; source data and alarms stay intact.
    void setHiddenItems(CalendarHiddenItems items);
    // Supply device-local badge metadata independently from event snapshots.
    void setEventBadges(CalendarEventBadges badges);
    // A recurring event can be inspected at the occurrence that was clicked.
    void selectEvent(std::string id, std::string occurrenceStart = {});
    // Advance today's marker without moving the user's selection.
    bool observeToday(iiCalendarIntegration::Date date);
    [[nodiscard]] iiCalendarIntegration::Date anchor() const noexcept { return anchor_; }
    [[nodiscard]] CalendarMode mode() const noexcept { return mode_; }
    // Date-only remote events use the current display zone during projection.
    [[nodiscard]] const std::string& displayTimeZone() const noexcept { return zone_.id(); }
    [[nodiscard]] CalendarScreen project(const std::vector<LocalCalendar>& calendars,
                                         const std::vector<iiCalendarIntegration::Event>& events,
                                         double gridWidth = CalendarGrid::width,
                                         double hourHeight = CalendarGrid::hourHeight) const;
private:
    iiCalendarIntegration::Date today_, anchor_;
    std::string systemZone_;
    iiCalendarIntegration::TimeZone zone_;
    CalendarMode mode_ = CalendarMode::Week;
    CalendarViewPreferences preferences_;
    std::map<std::string, bool, std::less<>> visibility_;
    std::optional<CalendarSet> calendarSet_;
    CalendarHiddenItems hiddenItems_;
    CalendarEventBadges eventBadges_;
    std::string selectedEvent_;
    std::optional<iiCalendarIntegration::Instant> selectedOccurrence_;
};
