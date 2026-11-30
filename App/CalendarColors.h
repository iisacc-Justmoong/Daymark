#pragma once
#include <array>
#include <cstddef>
#include <stdexcept>
#include <string_view>

// Semantic names only: their actual colors are resolved from LVUI tokens by
// the view model. Indices are persisted, so existing entries must remain stable.
struct CalendarColorOption final { std::string_view id, label; };
inline constexpr std::array calendarColorOptions{
    CalendarColorOption{"green", "Green"}, CalendarColorOption{"purple", "Purple"},
    CalendarColorOption{"blue", "Blue"}, CalendarColorOption{"orange", "Orange"},
    CalendarColorOption{"red", "Red"}
};
inline constexpr int automaticCalendarColor = -1;

// The agent API uses stable names, while an empty/automatic choice retains the
// legacy palette order. Invalid names cannot silently choose a different color.
inline int calendarColorIndex(std::string_view name) {
    if (name.empty() || name == "automatic") return automaticCalendarColor;
    for (std::size_t i = 0; i < calendarColorOptions.size(); ++i)
        if (calendarColorOptions[i].id == name) return static_cast<int>(i);
    throw std::invalid_argument("Unknown calendar color");
}
