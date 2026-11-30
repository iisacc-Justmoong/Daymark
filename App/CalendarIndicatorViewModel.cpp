#include "LoginViewModel.h"
#include <utility>

// The effect is owned by the caller. A replacement first removes the old
// presentation; invalid fallback zones are rejected before changing state.
void LoginViewModel::setIndicatorSink(std::function<ii::core::Result<void>(CalendarIndicatorPresentation)> sink,
                                      CalendarIndicatorCapabilities capabilities, std::string fallbackZone) {
    if(sink)(void)iiCalendarIntegration::TimeZone(fallbackZone);
    if(indicatorSink_) { try { (void)indicatorSink_({}); } catch (...) {} }
    indicatorSink_=std::move(sink); indicatorFallbackZone_=std::move(fallbackZone);publishedIndicator_.reset();
    const bool available=static_cast<bool>(indicatorSink_);
    indicatorDateSupported.set(available&&capabilities.iconDate); indicatorBadgeSupported.set(available&&capabilities.badge);
    indicatorStatusSupported.set(available&&capabilities.statusIcon); indicatorTextSupported.set(available&&capabilities.statusText);
    indicatorActionSupported.set(available&&capabilities.statusAction);
    indicatorTextInTooltip.set(available&&capabilities.statusText&&capabilities.statusTextInTooltip); indicatorStatus.set("");
}

// Only already-visible occurrences are considered. An external provider's
// ordinary event URL is not assumed to be a meeting link; grouped copies
// expose an action only if all copies identify the same conference.
void LoginViewModel::updateIndicatorEvents(const std::vector<CalendarDisplayItem>& items) {
    std::vector<CalendarIndicatorEvent> next;
    if(!workspace){indicatorEvents_.clear();return;}
    const auto verified=[&](const std::string& id) {
        const auto source=workspace->event(id);
        if(!source)return std::string{};
        const auto marked=source->links.find("conference");
        if(marked!=source->links.end() && calendarWebLink(marked->second))return marked->second;
        if(!workspace->externalCalendar(source->calendarId) && calendarWebLink(source->url))return source->url;
        return std::string{};
    };
    for(const auto& item:items) {
        if(item.task || item.completed || !item.occurrenceRange)continue;
        auto url=verified(item.id);
        for(const auto& copy:item.copies) if(verified(copy.id)!=url){url.clear();break;}
        next.push_back({item.key,item.displayTitle,*item.occurrenceRange,item.allDay,std::move(url)});
    }
    indicatorEvents_=std::move(next);
}

// Keep the last successfully published value only. Failed effects may retry on
// the next tick; no callback is retained after replacing the sink.
void LoginViewModel::updateIndicator(iiCalendarIntegration::Instant now) {
    indicatorTime_=now;
    if(!indicatorSink_)return;
    try {
        const auto zone=zoneName.get().empty() ? indicatorFallbackZone_ : zoneName.get();
        auto value=calendarIndicator(now,iiCalendarIntegration::TimeZone(zone),viewPreferences.get(),indicatorEvents_);
        if(publishedIndicator_ && *publishedIndicator_==value)return;
        if(auto result=indicatorSink_(value);!result){indicatorStatus.set("Could not update system indicators.");return;}
        publishedIndicator_=std::move(value);indicatorStatus.set("");
    } catch (...) { indicatorStatus.set("Could not update system indicators."); }
}

void LoginViewModel::indicatorEffectFailed() {
    publishedIndicator_.reset();
    indicatorStatus.set("Could not update system indicators.");
}

bool LoginViewModel::indicatorConferenceCurrent(std::string_view expected, iiCalendarIntegration::Instant now) const {
    if(expected.empty() || !indicatorSink_)return false;
    try {
        const auto zone=zoneName.get().empty() ? indicatorFallbackZone_ : zoneName.get();
        const auto state=calendarIndicator(now,iiCalendarIntegration::TimeZone(zone),viewPreferences.get(),indicatorEvents_);
        return state.statusVisible && state.conferenceUrl==expected;
    } catch (...) { return false; }
}
