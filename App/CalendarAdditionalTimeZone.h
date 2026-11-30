#pragma once
#include "CalendarPresentation.h"
#include <exception>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// One row on the selected day's secondary axis. Values own their text and
// have no access to the clock, calendar data, or operating-system resources.
struct CalendarAdditionalHour final {
    std::string id, label;
    bool operator==(const CalendarAdditionalHour&) const = default;
};

// A favorite row owns the zone identity and exact endpoint labels for one
// timed occurrence. It carries no calendar ownership or mutation authority.
struct CalendarFavoriteTimeZone final {
    std::string id, start, end;
    bool operator==(const CalendarFavoriteTimeZone&) const = default;
};

// Preserve sub-hour and historical second offsets rather than rounding them.
inline std::string calendarExactZoneOffset(int seconds) {
    const auto offset = static_cast<long long>(seconds);
    const auto magnitude = offset < 0 ? -offset : offset;
    std::ostringstream label;
    label << "GMT" << (offset < 0 ? '-' : '+') << magnitude / 3600;
    if (magnitude % 3600 != 0) label << ':' << std::setfill('0') << std::setw(2) << magnitude / 60 % 60;
    if (magnitude % 60 != 0) label << ':' << std::setfill('0') << std::setw(2) << magnitude % 60;
    return label.str();
}

// Timed endpoints are supplied as absolute instants by the caller; no date-only
// item is implicitly converted into a time or resolved against an ambient zone.
inline std::vector<CalendarFavoriteTimeZone> calendarFavoriteTimes(
    iiCalendarIntegration::TimeRange range, const std::vector<std::string>& zones) {
    if (range.end <= range.start) throw std::invalid_argument("Favorite time-zone details require a positive occurrence");
    std::vector<CalendarFavoriteTimeZone> result;
    result.reserve(zones.size());
    for (const auto& id : zones) {
        const iiCalendarIntegration::TimeZone zone(id);
        const auto label = [&](iiCalendarIntegration::Instant instant) {
            const auto local = zone.at(instant);
            return local.local.date.toString() + " " + local.local.time.toString() + " " + calendarExactZoneOffset(local.utcOffsetSeconds);
        };
        result.push_back({id, label(range.start), label(range.end)});
    }
    return result;
}

// Convert only explicitly supplied zones and date. Missing or ambiguous source
// wall times must remain distinguishable from a valid converted instant.
inline std::vector<CalendarAdditionalHour> calendarAdditionalHours(
    iiCalendarIntegration::Date date, const iiCalendarIntegration::TimeZone& primary, const iiCalendarIntegration::TimeZone& additional) {
    using namespace iiCalendarIntegration;
    std::vector<CalendarAdditionalHour> result;
    result.reserve(24);
    for (unsigned hour = 0; hour < 24; ++hour) {
        CalendarAdditionalHour row{std::to_string(hour), "—"};
        try {
            const auto instant = primary.resolve({date, Time(hour, 0)}, AmbiguousTime::Reject, MissingTime::Reject);
            const auto local = additional.at(instant);
            std::ostringstream label;
            label << calendarTimeLabel(local.local.time);
            if (local.local.time.second() != 0) label << ':' << std::setfill('0') << std::setw(2) << local.local.time.second();
            label << ' ' << calendarExactZoneOffset(local.utcOffsetSeconds);
            const auto dayDelta = local.local.date.epochDay() - date.epochDay();
            if (dayDelta != 0) label << ' ' << (dayDelta > 0 ? "+" : "") << dayDelta << 'd';
            row.label = label.str();
        } catch (const std::exception&) {
            // A missing or repeated primary wall hour has no unique instant.
        }
        result.push_back(std::move(row));
    }
    return result;
}
