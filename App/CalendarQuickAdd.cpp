#include "CalendarQuickAdd.h"
#include <iiCalendarIntegration>
#include <algorithm>
#include <cctype>
#include <iomanip>
#include <regex>
#include <sstream>

namespace {
std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}
std::string trim(std::string value) {
    const auto first = value.find_first_not_of(" \t"), last = value.find_last_not_of(" \t");
    return first == std::string::npos ? std::string() : value.substr(first, last - first + 1);
}
std::string localText(iiCalendarIntegration::Date date, int minute) {
    std::ostringstream output;
    output << date.toString() << ' ' << std::setfill('0') << std::setw(2) << minute / 60
           << ':' << std::setw(2) << minute % 60;
    return output.str();
}
int clockMinutes(int hour, int minute, const std::string& suffix) {
    if (minute < 0 || minute > 59) throw std::invalid_argument("Invalid minute");
    if (suffix.empty()) {
        if (hour < 0 || hour > 23) throw std::invalid_argument("Invalid hour");
    } else {
        if (hour < 1 || hour > 12) throw std::invalid_argument("Invalid hour");
        hour %= 12;
        if (suffix == "pm") hour += 12;
    }
    return hour * 60 + minute;
}
}

bool quickAddHasScheduleHint(std::string_view description) {
    if (description.size() > 1024) return true;
    const std::regex pattern(
        R"((\b(?:mon(?:day)?|tue(?:sday)?|wed(?:nesday)?|thu(?:rsday)?|fri(?:day)?|sat(?:urday)?|sun(?:day)?)\b)|(\b[0-9]{1,2}:[0-9])|(\b[0-9]{1,2}\s*(?:am|pm)\b)|(\b[0-9]{1,2}\s*(?:-|–)\s*[0-9]))",
        std::regex_constants::ECMAScript | std::regex_constants::icase);
    return std::regex_search(description.begin(), description.end(), pattern);
}

std::optional<CalendarQuickAddResult> parseQuickAdd(std::string_view description, iiCalendarIntegration::Date anchor, const std::string& zone) {
    if (description.size() > 1024) return std::nullopt;
    static const std::regex pattern(
        R"(^\s*(.+?)\s+(Mon(?:day)?|Tue(?:sday)?|Wed(?:nesday)?|Thu(?:rsday)?|Fri(?:day)?|Sat(?:urday)?|Sun(?:day)?)\s+([0-9]{1,2})(?::([0-9]{2}))?\s*(am|pm)?\s*(?:-|–)\s*([0-9]{1,2})(?::([0-9]{2}))?\s*(am|pm)?(?:\s*/([^\r\n]+))?\s*$)",
        std::regex_constants::ECMAScript | std::regex_constants::icase);
    const std::string input(description);
    std::smatch match;
    if (!std::regex_match(input, match, pattern)) return std::nullopt;
    try {
        const auto title = trim(match[1].str()), location = trim(match[9].str());
        if (title.empty() || title.size() > 256) return std::nullopt;
        const auto weekday = lower(match[2].str()).substr(0, 3);
        const std::string weekdays[] = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};
        const auto found = std::find(std::begin(weekdays), std::end(weekdays), weekday);
        if (found == std::end(weekdays)) return std::nullopt;
        const auto target = static_cast<unsigned>(found - std::begin(weekdays)) + 1;
        const auto startDate = anchor.addDays((target + 7 - anchor.weekday()) % 7);
        auto startSuffix = lower(match[5].str()), endSuffix = lower(match[8].str());
        const bool inferredStart = startSuffix.empty() && !endSuffix.empty();
        if (startSuffix.empty()) startSuffix = endSuffix;
        if (endSuffix.empty()) endSuffix = startSuffix;
        int start = clockMinutes(std::stoi(match[3].str()), match[4].matched ? std::stoi(match[4].str()) : 0, startSuffix);
        const int end = clockMinutes(std::stoi(match[6].str()), match[7].matched ? std::stoi(match[7].str()) : 0, endSuffix);
        if (inferredStart && start >= end) start = (start + 12 * 60) % (24 * 60);
        const auto endDate = end <= start ? startDate.addDays(1) : startDate;
        const iiCalendarIntegration::TimeZone timeZone(zone);
        const auto from = timeZone.resolve({startDate, iiCalendarIntegration::Time(static_cast<unsigned>(start / 60), static_cast<unsigned>(start % 60))});
        const auto to = timeZone.resolve({endDate, iiCalendarIntegration::Time(static_cast<unsigned>(end / 60), static_cast<unsigned>(end % 60))});
        if (to <= from) return std::nullopt;
        CalendarQuickAddResult result{title, localText(startDate, start), localText(endDate, end), location, {}};
        result.preview = result.start + " – " + result.end;
        if (!result.location.empty()) result.preview += " · " + result.location;
        return result;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}
