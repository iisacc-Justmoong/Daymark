#include "CalendarNotifications.h"
#include <algorithm>
#include <stdexcept>

CalendarNotificationPlan calendarPlanNotifications(const std::vector<iiCalendarIntegration::Event>& events,
        const std::set<std::string>& allowed, iiCalendarIntegration::Instant now,
        iiCalendarIntegration::Duration horizon, std::size_t maximum) {
    using namespace iiCalendarIntegration;
    if (horizon <= Duration() || !maximum) throw std::invalid_argument("A positive notification horizon and limit are required");
    const auto end = now + horizon;
    const CalendarRegistry registry;
    std::vector<CalendarNotification> candidates;
    bool incomplete = false;
    for (const auto& event : events) {
        if (!allowed.contains(event.calendarId) || event.id.empty() || event.status == EventStatus::Completed ||
            event.status == EventStatus::Cancelled || !event.range()) continue;
        if (event.properties.contains("external.remindersUnresolved")) incomplete = true;
        if (event.alarms.empty()) continue;
        Duration maxLead;
        for (const auto& alarm : event.alarms)
            if (alarm.action == "display" && alarm.beforeStart >= Duration()) maxLead = std::max(maxLead, alarm.beforeStart);
        const auto occurrences = expand(event, {now, end + maxLead}, registry);
        for (const auto& occurrence : occurrences) {
            for (std::size_t index = 0; index < event.alarms.size(); ++index) {
                const auto& alarm = event.alarms[index];
                if (alarm.action != "display" || alarm.beforeStart < Duration()) continue;
                const auto due = occurrence.range.start - alarm.beforeStart;
                if (due <= now || due >= end) continue;
                if (candidates.size() >= 100000) throw std::length_error("Notification expansion limit exceeded");
                auto id = "daymark:" + std::to_string(event.id.size()) + ":" + event.id + ":" +
                    occurrence.range.start.toString() + ":" + std::to_string(index);
                candidates.push_back({std::move(id), event.title, due});
            }
        }
    }
    std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
        return a.due == b.due ? a.id < b.id : a.due < b.due;
    });
    CalendarNotificationPlan result; result.truncated = candidates.size() > maximum; result.incomplete = incomplete;
    if (result.truncated) candidates.resize(maximum);
    result.items = std::move(candidates); return result;
}
