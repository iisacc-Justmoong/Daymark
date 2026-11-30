#pragma once
#include <iiCalendarIntegration>
#include <optional>
#include <string>
#include <string_view>

struct CalendarQuickAddResult final {
    std::string title, start, end, location, preview;
};

// A bounded English weekday/time grammar. Unsupported descriptions leave the draft untouched.
[[nodiscard]] std::optional<CalendarQuickAddResult> parseQuickAdd(
    std::string_view description, iiCalendarIntegration::Date anchor, const std::string& zone);

// Recognize apparent schedule syntax even when it is incomplete or invalid.
// This is a conservative hint, not a date parser; the caller decides whether
// to ask for confirmation before using the unchanged draft schedule.
[[nodiscard]] bool quickAddHasScheduleHint(std::string_view description);

