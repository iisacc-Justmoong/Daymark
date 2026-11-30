#pragma once
#include <filesystem>
#include <optional>
#include <span>
#include <string>

// An explicitly selected isolated file never reuses account credentials or
// system notifications. The calling host owns the path and its lifetime.
struct CalendarLaunchOptions final {
    std::optional<std::filesystem::path> isolatedWorkspace;
};

// Parse only Daymark's optional isolation argument. Reject malformed and
// repeated options before starting a window or accessing persistent data.
[[nodiscard]] CalendarLaunchOptions calendarLaunchOptions(std::span<const std::string> arguments);
