#include "CalendarIndicator.h"
#include "CalendarIndicatorNativePolicy.h"
#include <iiCalendarIntegration>
#include <stdexcept>
#include <vector>

// Pure projection of synthetic events: this never creates a host or calls an
// operating system. Times are deliberately absolute to catch zone mistakes.
int main() {
    using namespace iiCalendarIntegration;
    const auto check=[](bool value,const char* message){if(!value)throw std::runtime_error(message);};
    const auto at=[](const char* value){return Instant::parse(value);};
    const auto now=at("2026-11-27T05:00:00Z");
    const TimeZone zone("Asia/Seoul");
    const std::vector<CalendarIndicatorEvent> events{
        {"current", "Current meeting", {at("2026-11-27T04:30:00Z"),at("2026-11-27T05:11:00Z")}, false, "https://meet.example/current"},
        {"next", "Next meeting", {at("2026-11-27T06:00:00Z"),at("2026-11-27T07:00:00Z")}, false, ""},
        {"all-day", "All day", {at("2026-11-26T15:00:00Z"),at("2026-11-27T15:00:00Z")}, true, ""},
        {"tomorrow", "Tomorrow", {at("2026-11-28T02:00:00Z"),at("2026-11-28T03:00:00Z")}, false, ""},
        {"finished", "Finished", {at("2026-11-27T03:00:00Z"),at("2026-11-27T04:00:00Z")}, false, ""},
    };
    CalendarViewPreferences settings;
    auto view=calendarIndicator(now,zone,settings,events);
    // A saved preference must not paint the date on the macOS Dock. The
    // numeric badge and menu-bar functions remain independently supported.
    const ii::gui::DesktopIndicatorCapabilities full{true,true,true,true,true};
    const auto mac=calendarIndicatorNativePlan(ii::gui::HostBackend::cocoa,full,view.showIconDate);
    check(view.showIconDate && !mac.capabilities.iconDate && !mac.drawIconDate && mac.capabilities.badge &&
          mac.capabilities.statusIcon && mac.capabilities.statusText && mac.capabilities.statusAction &&
          !mac.capabilities.statusTextInTooltip,"macOS Dock still accepts a date overlay or lost another indicator");
    const auto windows=calendarIndicatorNativePlan(ii::gui::HostBackend::win32,full,view.showIconDate);
    const auto windowsOff=calendarIndicatorNativePlan(ii::gui::HostBackend::win32,full,false);
    check(windows.capabilities.iconDate && windows.drawIconDate && windows.capabilities.statusTextInTooltip &&
          !windowsOff.drawIconDate && windowsOff.capabilities.iconDate,"Windows icon date capability or preference changed");
    const auto missing=calendarIndicatorNativePlan(ii::gui::HostBackend::win32,{},true);
    check(!missing.capabilities.iconDate && !missing.drawIconDate,"An unsupported host accepted a date overlay");
    check(view.day==27 && view.statusVisible && view.statusText.find("Current meeting")!=std::string::npos && view.badge=="3", "Current item or today's badge is wrong");
    check(view.conferenceUrl=="https://meet.example/current" && view.statusText.find("left")==std::string::npos,"Default call or remaining-time state is wrong");
    settings.statusRemaining=true;
    view=calendarIndicator(now,zone,settings,events);
    check(view.statusText.find("11 min left")!=std::string::npos,"Active item remaining time is wrong");
    view=calendarIndicator(at("2026-11-27T05:11:00Z"),zone,settings,events);
    check(view.statusText.find("Next meeting")!=std::string::npos && view.statusText.find("left")==std::string::npos && view.badge=="2", "Completed item remained active");
    settings.statusVisible=false; settings.badgeUpcoming=false; settings.iconDate=false;
    view=calendarIndicator(now,zone,settings,events);
    check(!view.statusVisible && view.badge.empty() && view.conferenceUrl.empty() && !view.showIconDate, "Disabled indicators still expose their data");
    settings.statusVisible=true; settings.statusUpcoming=false; settings.statusConference=false;
    view=calendarIndicator(now,zone,settings,events);
    check(view.statusText=="27" && view.conferenceUrl.empty(),"Independent status controls did not preserve the date");
    settings.statusUpcoming=true;
    const std::vector<CalendarIndicatorEvent> unsafe{{"one","Alpha\nBeta",{at("2026-11-27T05:00:00Z"),at("2026-11-27T05:00:01Z")},false,""}};
    view=calendarIndicator(now,zone,settings,unsafe);
    check(view.statusText.find("Alpha Beta")!=std::string::npos && view.statusText.find('\n')==std::string::npos,
          "System text retained a control character");
    const auto newYork=calendarIndicator(at("2026-11-01T02:00:00Z"),TimeZone("America/New_York"),settings,{});
    const auto seoul=calendarIndicator(at("2026-11-01T02:00:00Z"),TimeZone("Asia/Seoul"),settings,{});
    check(newYork.day==31 && seoul.day==1,"Display time-zone date did not follow the supplied instant");
}
