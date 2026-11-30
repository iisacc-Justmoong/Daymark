#pragma once

#include <string>
#include <vector>

// Identity is the provider account plus its actual task-list identifier;
// the title is presentation metadata and cannot establish ownership.
struct CalendarSetTaskList final {
    std::string accountId, listId, name;
    bool operator==(const CalendarSetTaskList&) const = default;
};

// The weekday mask uses ISO Monday bit 0 through Sunday bit 6. Times are
// wall-clock minutes in the currently selected display zone.
struct CalendarSetTimeRule final {
    bool enabled = false;
    int weekdays = 31, startMinute = 540, endMinute = 1080;
    bool operator==(const CalendarSetTimeRule&) const = default;
};

// A set is workspace-owned metadata. Its members are identities, not owned
// calendar or task data; an unavailable source is retained for recovery.
struct CalendarSet final {
    std::string id, name;
    std::vector<std::string> calendarIds;
    std::vector<CalendarSetTaskList> taskLists;
    std::string defaultCalendarId, defaultTaskAccountId, defaultTaskListId;
    CalendarSetTimeRule timeRule;
    bool operator==(const CalendarSet&) const = default;
};

// Empty activeId means the unfiltered workspace. Callers serialize updates.
struct CalendarSetState final {
    std::vector<CalendarSet> sets;
    std::string activeId;
    // Persist the pre-automation choice and the active/suppressed occurrence so
    // restarting cannot revive a rule or lose the user's manual choice.
    std::string automaticSetId, automaticRestoreId, automaticWindow, suppressedWindow;
    bool operator==(const CalendarSetState&) const = default;
};
