#pragma once
#include "CalendarViewPreferences.h"
#include <iiCalendarIntegration>
#include <span>
#include <string>

// A verified visible occurrence supplied by the calendar projection. The
// caller owns the source data; the status calculation performs no I/O.
struct CalendarIndicatorEvent final {
    std::string id, title;
    iiCalendarIntegration::TimeRange range;
    bool allDay = false;
    // Nonempty only when the source explicitly identifies a conference URL.
    std::string conferenceUrl;
};

// This value is independent of native objects and can be evaluated headlessly.
struct CalendarIndicatorPresentation final {
    unsigned day = 0;
    bool showIconDate = false, statusVisible = false;
    std::string statusText, badge, conferenceUrl, conferenceTitle;
    bool operator==(const CalendarIndicatorPresentation&) const = default;
};

// Each native surface is independent: a host may support an icon but no tray.
struct CalendarIndicatorCapabilities final {
    bool iconDate=false, badge=false, statusIcon=false, statusText=false, statusAction=false;
    bool statusTextInTooltip=false;
};

// Project a supplied instant and already-filtered occurrences. Active timed
// items precede future items; ongoing all-day items count only in the badge.
// The caller serializes data access and is responsible for native publication.
[[nodiscard]] CalendarIndicatorPresentation calendarIndicator(
    iiCalendarIntegration::Instant now, const iiCalendarIntegration::TimeZone& zone,
    const CalendarViewPreferences& preferences, std::span<const CalendarIndicatorEvent> events);
