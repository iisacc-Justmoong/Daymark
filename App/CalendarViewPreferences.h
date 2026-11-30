#pragma once

#include <algorithm>
#include <array>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

// A copyable display-only snapshot: it owns no calendar data or system resource.
// Weekdays follow ISO numbering. Defaults preserve the original Daymark view.
// Callers serialize mutations and validate before publishing or persisting it.
struct CalendarViewPreferences final {
    // Shared by validation and the selector so both expose the same choices.
    static constexpr std::array visibleHourCounts{6, 8, 10, 12, 24};
    // The native selector supports at most 400 entries.
    static constexpr std::size_t maxFavoriteTimeZones = 400;
    int weekStart = 1;
    int weekDays = 7;
    int monthWeeks = 6;
    int agendaDays = 30;
    int dayStartHour = 8;
    int dayEndHour = 18;
    int visibleHours = 10;
    int eventTextSize = 1; // 0 small, 1 medium, 2 large, resolved through LVUI tokens.
    // ISO Monday is bit 0; Saturday and Sunday are selected initially.
    int weekendDays = 96;
    bool weekStartsOnSelectedDay = false;
    bool showEventEndTimes = true;
    bool showTasksInCalendar = true;
    bool showCompletedTasks = true;
    bool showWeekNumbers = false;
    bool dimPastDays = false;
    bool multiDayInAllDayArea = false;
    // A presentation-only choice; underlying occurrences and alarms remain intact.
    bool combineIdenticalEvents = false;
    // Legacy persisted value retained for data migration; personal views ignore it.
    bool showDeclinedEvents = false;
    // Reveal user-hidden occurrences and connected tasks without altering them.
    bool showHiddenItems = false;
    // The Figma default shows explicitly assigned, device-local badges.
    bool showEmojiBadges = true;
    // Disabled until the user explicitly permits location map requests.
    bool showLocationMaps = false;
    // System indicators are presentation-only; date and badge are independent.
    bool iconDate = true, statusVisible = true, statusUpcoming = true;
    bool statusRemaining = false, statusConference = true, badgeUpcoming = true;
    // The last explicit choice survives turning the override off. An empty
    // choice is valid only while the presentation uses the injected system zone.
    bool overrideDisplayTimeZone = false;
    std::string displayTimeZone;
    // The additional axis is independent of the primary display override.
    bool showAdditionalTimeZone = false;
    std::string additionalTimeZone;
    bool showFavoriteTimeZones = false;
    std::vector<std::string> favoriteTimeZones;
    bool organizeTasksByList = false;
    // A custom first week contains this month/day and follows the displayed
    // week start. The date remains available when ISO numbering is selected.
    bool customWeekNumberStart = false;
    int customWeekStartMonth = 1, customWeekStartDay = 1;
    bool operator==(const CalendarViewPreferences&) const = default;
};

// Reject unsupported values before publishing or persisting any part of a change.
inline void validateCalendarViewPreferences(const CalendarViewPreferences& value) {
    static constexpr std::array daysPerMonth{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (value.customWeekStartMonth < 1 || value.customWeekStartMonth > 12 || value.customWeekStartDay < 1 ||
        value.customWeekStartDay > daysPerMonth[static_cast<std::size_t>(value.customWeekStartMonth - 1)])
        throw std::invalid_argument("Custom first-week date must exist every year");
    if ((value.weekStart != 1 && value.weekStart != 6 && value.weekStart != 7) ||
        (value.weekDays != 5 && value.weekDays != 7) ||
        (value.monthWeeks != 4 && value.monthWeeks != 5 && value.monthWeeks != 6) ||
        (value.agendaDays != 7 && value.agendaDays != 14 && value.agendaDays != 30 && value.agendaDays != 90) ||
        value.dayStartHour < 0 || value.dayStartHour >= 24 || value.dayEndHour < 1 ||
        value.dayEndHour > 24 || value.dayStartHour >= value.dayEndHour ||
        value.eventTextSize < 0 || value.eventTextSize > 2 || value.weekendDays < 0 || value.weekendDays > 127 ||
        value.displayTimeZone.size() > 256 || value.additionalTimeZone.size() > 256 ||
        (value.overrideDisplayTimeZone && value.displayTimeZone.empty()) ||
        (value.showAdditionalTimeZone && value.additionalTimeZone.empty()) ||
        std::find(CalendarViewPreferences::visibleHourCounts.begin(), CalendarViewPreferences::visibleHourCounts.end(), value.visibleHours) == CalendarViewPreferences::visibleHourCounts.end())
        throw std::invalid_argument("Unsupported calendar view preference");
    if (value.favoriteTimeZones.size() > CalendarViewPreferences::maxFavoriteTimeZones)
        throw std::invalid_argument("Too many favorite time zones");
    std::set<std::string, std::less<>> unique;
    for (const auto& id : value.favoriteTimeZones)
        if (id.empty() || id.size() > 256 || id.find_first_of("\n\r") != std::string::npos || !unique.insert(id).second)
            throw std::invalid_argument("Invalid favorite time zone");
}

// A pure ISO-weekday lookup shared by calendar and picker projections.
[[nodiscard]] inline bool calendarWeekendDay(unsigned weekday, int mask) noexcept {
    return weekday >= 1 && weekday <= 7 && (mask & (1 << (weekday - 1))) != 0;
}
