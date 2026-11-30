#include "CalendarLaunchOptions.h"
#include <stdexcept>

CalendarLaunchOptions calendarLaunchOptions(std::span<const std::string> arguments) {
    CalendarLaunchOptions result;
    for (std::size_t index = 1; index < arguments.size(); ++index) {
        if (arguments[index] != "--isolated-workspace") continue;
        if (result.isolatedWorkspace || index + 1 == arguments.size())
            throw std::invalid_argument("An isolated workspace requires one absolute file path");
        const auto& encoded = arguments[++index];
        auto path = std::filesystem::path(std::u8string(encoded.begin(), encoded.end()));
        if (!path.is_absolute() || path.filename().empty())
            throw std::invalid_argument("An isolated workspace requires one absolute file path");
        result.isolatedWorkspace = std::move(path);
    }
    return result;
}
