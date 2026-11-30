#include "CalendarProvider.h"
#include <stdexcept>

// Browser and device routes are explicit choices and never silently switch.
int main() {
    using enum CalendarConnectionRoute;
    for (auto provider : {CalendarProvider::Google, CalendarProvider::Outlook}) {
        if (calendarConnectionRoute(provider, true, true) != Browser ||
            calendarConnectionRoute(provider, true, false) != RegistrationRequired ||
            calendarConnectionRoute(provider, false, true) != Browser ||
            calendarConnectionRoute(provider, false, false) != RegistrationRequired)
            throw std::runtime_error("Browser and device fallback routing is incorrect");
    }
    if (calendarConnectionRoute(CalendarProvider::ICloud, true, false) != Device ||
        calendarConnectionRoute(CalendarProvider::ICloud, false, false) != Unsupported ||
        calendarConnectionRoute(CalendarProvider::Device, true, false) != Device ||
        calendarConnectionRoute(CalendarProvider::Device, false, false) != Unsupported)
        throw std::runtime_error("iCloud device availability is incorrect");
}
