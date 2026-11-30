#include "CalendarIndicator.h"
#include <iiSDKCore/Core/Text/Utf8.h>
#include <algorithm>
#include <limits>

namespace {
// The system surface is single-line and bounded. Preserve whole UTF-8 code
// points and replace control characters rather than sending them to the OS.
std::string statusTitle(std::string value) {
    if (!ii::core::valid_utf8(value)) return {};
    for (auto& c : value) if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) == 0x7f) c=' ';
    if (value.size() > 256) {
        value.resize(256);
        while (!value.empty() && !ii::core::valid_utf8(value)) value.pop_back();
    }
    const auto first=value.find_first_not_of(' ');
    if(first==std::string::npos)return {};
    const auto last=value.find_last_not_of(' ');
    return value.substr(first,last-first+1);
}

// Active occurrences win; ties remain deterministic across refresh order.
bool earlier(const CalendarIndicatorEvent& left,const CalendarIndicatorEvent& right,iiCalendarIntegration::Instant now) {
    const bool activeLeft=left.range.start<=now, activeRight=right.range.start<=now;
    if(activeLeft!=activeRight)return activeLeft;
    if(activeLeft && left.range.end!=right.range.end)return left.range.end<right.range.end;
    if(left.range.start!=right.range.start)return left.range.start<right.range.start;
    return left.id<right.id;
}
}

CalendarIndicatorPresentation calendarIndicator(iiCalendarIntegration::Instant now,
    const iiCalendarIntegration::TimeZone& zone,const CalendarViewPreferences& preferences,
    std::span<const CalendarIndicatorEvent> events) {
    CalendarIndicatorPresentation result;
    const auto today=zone.at(now).local.date; const auto dayRange=zone.dayRange(today);
    result.day=today.day();result.showIconDate=preferences.iconDate;result.statusVisible=preferences.statusVisible;
    const CalendarIndicatorEvent* current=nullptr; const CalendarIndicatorEvent* call=nullptr;
    std::size_t count=0;
    for(const auto& event:events) {
        if(event.range.end<=event.range.start || event.range.end<=now)continue;
        if(event.range.start<dayRange.end && event.range.end>dayRange.start)++count;
        if(event.allDay)continue;
        if(!current || earlier(event,*current,now))current=&event;
        if(!event.conferenceUrl.empty() && (!call || earlier(event,*call,now)))call=&event;
    }
    if(preferences.badgeUpcoming && count)result.badge=count>999 ? "999+" : std::to_string(count);
    if(!result.statusVisible)return result;
    result.statusText=std::to_string(result.day);
    if(preferences.statusUpcoming && current) {
        auto title=statusTitle(current->title);
        if(!title.empty())result.statusText+=" · "+title;
        if(preferences.statusRemaining && current->range.start<=now) {
            const auto duration=current->range.end-now;
            const auto seconds=duration.seconds();
            const auto minutes=seconds/60 + ((seconds%60 || duration.fraction()) ? 1 : 0);
            result.statusText+=" · "+std::to_string(minutes)+" min left";
        }
    }
    if(preferences.statusConference && call) {
        result.conferenceUrl=call->conferenceUrl;result.conferenceTitle=statusTitle(call->title);
    }
    return result;
}
