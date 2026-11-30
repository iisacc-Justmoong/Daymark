#pragma once

#include "CalendarSets.h"
#include <iiCalendarIntegration>
#include <algorithm>
#include <optional>
#include <string>

// A window is identified by its set, rule, time zone and starting local date;
// both occurrences of a repeated daylight-saving hour share one identity.
struct CalendarSetTimeMatch final {
    std::string setId, windowKey;
    bool operator==(const CalendarSetTimeMatch&) const = default;
};

// Evaluate only supplied state and time. Resolve a repeated start to its
// earlier instant and repeated end to its later instant, so the whole window
// stays continuous. Missing wall times shift forward through the DST gap.
// The first matching set wins and an overnight mask applies to the start date.
inline std::optional<CalendarSetTimeMatch> matchCalendarSetTime(
        const CalendarSetState& state, iiCalendarIntegration::Instant now, const iiCalendarIntegration::TimeZone& zone) {
    const auto local = zone.at(now).local;
    for (const auto& set : state.sets) {
        const auto& rule = set.timeRule;
        if (!rule.enabled) continue;
        const bool overnight = rule.endMinute < rule.startMinute;
        for (int offset = 0; offset >= (overnight ? -1 : 0); --offset) {
            const auto startDate = local.date.addDays(offset);
            if ((rule.weekdays & (1 << (startDate.weekday() - 1))) == 0) continue;
            const auto endDate = overnight ? startDate.addDays(1) : startDate;
            const auto time = [](int minute) {
                return iiCalendarIntegration::Time(static_cast<unsigned>(minute / 60), static_cast<unsigned>(minute % 60));
            };
            const auto start = zone.resolve({startDate, time(rule.startMinute)}, iiCalendarIntegration::AmbiguousTime::Earlier,
                                            iiCalendarIntegration::MissingTime::ShiftForward);
            const auto end = zone.resolve({endDate, time(rule.endMinute)}, iiCalendarIntegration::AmbiguousTime::Later,
                                          iiCalendarIntegration::MissingTime::ShiftForward);
            if (start >= end || now < start || now >= end) continue;
            return CalendarSetTimeMatch{set.id, std::to_string(set.id.size()) + ":" + set.id + ":" + startDate.toString() + ":" +
                std::to_string(rule.weekdays) + ":" + std::to_string(rule.startMinute) + ":" + std::to_string(rule.endMinute) + ":" + zone.id()};
        }
    }
    return std::nullopt;
}

// Return a new value; the caller persists it before publishing any transition.
// Manual selections suppress the current window and take precedence until it ends.
inline CalendarSetState advanceCalendarSetTime(CalendarSetState state, iiCalendarIntegration::Instant now,
                                                const iiCalendarIntegration::TimeZone& zone) {
    const auto match = matchCalendarSetTime(state, now, zone);
    if (state.suppressedWindow == "*") {
        state.suppressedWindow = match ? match->windowKey : "";
        if (match) return state;
    }
    if (match && state.suppressedWindow == match->windowKey) return state;
    if (!state.suppressedWindow.empty()) state.suppressedWindow.clear();
    if (match) {
        if (state.automaticSetId.empty()) state.automaticRestoreId = state.activeId;
        state.activeId = match->setId; state.automaticSetId = match->setId; state.automaticWindow = match->windowKey;
    } else if (!state.automaticSetId.empty()) {
        const bool restoreExists = state.automaticRestoreId.empty() || std::ranges::any_of(state.sets, [&](const auto& item) {
            return item.id == state.automaticRestoreId;
        });
        state.activeId = restoreExists ? state.automaticRestoreId : std::string();
        state.automaticSetId.clear(); state.automaticRestoreId.clear(); state.automaticWindow.clear();
    }
    return state;
}

// A manual set change wins over any current time window. A wildcard covers a
// change immediately before the host's next clock tick without reading a clock.
inline void preserveManualCalendarSetChoice(const CalendarSetState& previous, CalendarSetState& next) {
    if (next.activeId == previous.activeId) return;
    const bool hasRules = std::ranges::any_of(next.sets, [](const auto& set) { return set.timeRule.enabled; });
    next.suppressedWindow = hasRules ? (previous.automaticWindow.empty() ? "*" : previous.automaticWindow) : "";
    next.automaticSetId.clear(); next.automaticRestoreId.clear(); next.automaticWindow.clear();
}
