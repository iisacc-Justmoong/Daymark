#pragma once

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>

// A workspace-owned snapshot for new-item defaults. An empty calendar ID
// means automatic selection; nonempty IDs remain stable across display names.
// Values contain no calendar data, credentials, or external resource handles.
struct CalendarCreationPreferences final {
    static constexpr std::array eventDurations{15, 30, 60, 90, 120};
    std::string defaultCalendarId;
    int eventDurationMinutes = 60;
    // Empty account with a nonempty list denotes a local calendar's task list.
    std::string defaultTaskAccountId, defaultTaskListId, defaultTaskListName;
    bool goTodayAfterAdding = false;
    bool operator==(const CalendarCreationPreferences&) const = default;
};

// Reject unsupported durations before a snapshot is committed or published.
inline void validateCalendarCreationPreferences(const CalendarCreationPreferences& value) {
    const auto& durations = CalendarCreationPreferences::eventDurations;
    if (std::find(durations.begin(), durations.end(), value.eventDurationMinutes) == durations.end())
        throw std::invalid_argument("Unsupported default event duration");
    if (!value.defaultTaskAccountId.empty() && value.defaultTaskListId.empty())
        throw std::invalid_argument("A task account requires an explicit task list");
    if (value.defaultTaskListId.empty() && !value.defaultTaskListName.empty())
        throw std::invalid_argument("A task list name requires an explicit identity");
}
