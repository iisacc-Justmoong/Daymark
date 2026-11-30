#include "CalendarAgent.h"
#include "CalendarWorkspace.h"
#include "CalendarLaunchOptions.h"
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    if ((argc != 2 && argc != 4) || std::string(argv[1]) != "--mcp-stdio" ||
        (argc == 4 && std::string(argv[2]) != "--isolated-workspace")) {
        std::cerr << "Usage: DaymarkAgent --mcp-stdio [--isolated-workspace <absolute-file>]\n";
        return 2;
    }
    try {
        std::vector<std::string> arguments(argv, argv + argc);
        const auto options = calendarLaunchOptions(arguments);
        runCalendarAgent(std::cin, std::cout, readNativeInternetAccounts, [options] {
            return options.isolatedWorkspace ? std::make_shared<CalendarWorkspace>("daymark-local", *options.isolatedWorkspace)
                                             : openPersistentCalendarWorkspace("daymark-local");
        });
    } catch (const std::exception& error) {
        std::cerr << "Could not start DaymarkAgent: " << error.what() << '\n';
        return 1;
    }
    return 0;
}

