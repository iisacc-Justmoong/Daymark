#include "CalendarLaunchOptions.h"
#include <stdexcept>
#include <vector>

template<class F> void rejects(F action) {
    try { action(); } catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("Invalid isolation option was accepted");
}
int main() {
    const std::vector<std::string> normal{"Daymark"};
    if (calendarLaunchOptions(normal).isolatedWorkspace) throw std::runtime_error("Default workspace changed");
#ifdef _WIN32
    const std::string absolute = "C:/Daymark-test/workspace.sqlite";
#else
    const std::string absolute = "/tmp/daymark-test/workspace.sqlite";
#endif
    const std::vector<std::string> isolated{"Daymark", "--isolated-workspace", absolute};
    if (calendarLaunchOptions(isolated).isolatedWorkspace != std::filesystem::path(std::u8string(absolute.begin(), absolute.end())))
        throw std::runtime_error("The selected workspace was not retained");
    rejects([] { (void)calendarLaunchOptions(std::vector<std::string>{"Daymark", "--isolated-workspace"}); });
    rejects([] { (void)calendarLaunchOptions(std::vector<std::string>{"Daymark", "--isolated-workspace", "relative.sqlite"}); });
    rejects([&] { (void)calendarLaunchOptions(std::vector<std::string>{"Daymark", "--isolated-workspace", absolute, "--isolated-workspace", absolute}); });
}
