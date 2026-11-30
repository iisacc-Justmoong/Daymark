#pragma once

#include <iiCalendarIntegration>
#include <iiSDKCore>
#include "CalendarViewPreferences.h"
#include <array>
#include <cstdint>
#include <exception>
#include <string>
#include <string_view>
#include <stdexcept>
#include <utility>
#include <vector>

// One selectable date in the date picker's six-week calendar grid.
struct CalendarPickerDay final {
    std::string id, label;
    bool currentMonth = false, selected = false;
    bool weekend = false;
    bool operator==(const CalendarPickerDay&) const = default;
};

// Owns the displayed month independently of the application's calendar view.
class CalendarDatePickerViewModel final {
public:
    ii::core::Observable<std::string> heading{""};
    ii::core::Observable<std::vector<CalendarPickerDay>> days{};

    // The host supplies the same validated week start as the calendar grids.
    void setWeekStart(int day) {
        if (day != 1 && day != 6 && day != 7) throw std::invalid_argument("Invalid week start");
        weekStart_ = day;
        publish();
    }

    // The selected weekday mask is view-only and never changes a draft date.
    void setWeekendDays(int mask) {
        if (mask < 0 || mask > 127) throw std::invalid_argument("Invalid weekend weekdays");
        weekendDays_ = mask;
        publish();
    }

    // Begin a picker session at a valid ISO date without changing the draft.
    [[nodiscard]] bool showDate(std::string_view value) {
        const auto previousSelected = selected_;
        const auto previousMonth = month_;
        try {
            const auto selected = iiCalendarIntegration::Date::parse(std::string(value));
            selected_ = selected;
            month_ = iiCalendarIntegration::Date(selected.year(), selected.month(), 1);
            publish();
            return true;
        } catch (const std::exception&) {
            selected_ = previousSelected;
            month_ = previousMonth;
            return false;
        }
    }

    // Navigate whole months; an out-of-range transition preserves the current view.
    void moveMonth(int amount) {
        const auto previousMonth = month_;
        try {
            month_ = month_.addMonths(amount);
            publish();
        } catch (const std::exception&) {
            // The existing month remains usable at the supported date boundary.
            month_ = previousMonth;
        }
    }

private:
    // Publish all rows together so navigation never exposes a partial calendar.
    void publish() {
        static constexpr std::array months{"January", "February", "March", "April", "May", "June",
                                           "July", "August", "September", "October", "November", "December"};
        const auto first = month_.addDays(-((static_cast<int>(month_.weekday()) - weekStart_ + 7) % 7));
        std::vector<CalendarPickerDay> cells;
        cells.reserve(42);
        for (int index = 0; index < 42; ++index) {
            const auto date = first.addDays(index);
            cells.push_back({date.toString(), std::to_string(date.day()),
                             date.month() == month_.month() && date.year() == month_.year(), date == selected_,
                             calendarWeekendDay(date.weekday(), weekendDays_)});
        }
        heading.set(std::string(months.at(month_.month() - 1)) + " " + std::to_string(month_.year()));
        days.set(std::move(cells));
    }

    iiCalendarIntegration::Date selected_{1970, 1, 1};
    iiCalendarIntegration::Date month_{1970, 1, 1};
    int weekStart_ = 1;
    int weekendDays_ = 96;
};

// Keeps an uncommitted hour/minute choice separate from the event draft.
class CalendarTimePickerViewModel final {
public:
    const std::vector<std::string> hours = choices(24);
    const std::vector<std::string> minutes = choices(60);
    ii::core::Observable<int> hour{0}, minute{0};

    // Load an HH:MM value without accepting invalid or partial selections.
    [[nodiscard]] bool showTime(std::string_view value) {
        if (value.size() != 5 || value[2] != ':' || value[0] < '0' || value[0] > '9' ||
            value[1] < '0' || value[1] > '9' || value[3] < '0' || value[3] > '9' ||
            value[4] < '0' || value[4] > '9') return false;
        const int nextHour = (value[0] - '0') * 10 + value[1] - '0';
        const int nextMinute = (value[3] - '0') * 10 + value[4] - '0';
        if (nextHour >= 24 || nextMinute >= 60) return false;
        hour.set(nextHour);
        minute.set(nextMinute);
        return true;
    }

    // Ignore out-of-range selector callbacks instead of corrupting the draft.
    void chooseHour(int index) { if (index >= 0 && index < 24) hour.set(index); }
    void chooseMinute(int index) { if (index >= 0 && index < 60) minute.set(index); }

    // Return the currently staged selection in the event editor's local format.
    [[nodiscard]] std::string value() const { return hours.at(hour.get()) + ":" + minutes.at(minute.get()); }

private:
    // Populate zero-padded options once per independent picker view model.
    [[nodiscard]] static std::vector<std::string> choices(int count) {
        std::vector<std::string> result;
        result.reserve(static_cast<std::size_t>(count));
        for (int index = 0; index < count; ++index)
            result.push_back((index < 10 ? "0" : "") + std::to_string(index));
        return result;
    }
};
