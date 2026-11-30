#include "CalendarAgent.h"
#include "CalendarWorkspace.h"
#include <iiJson>
#include <algorithm>
#include <stdexcept>
#include <sstream>
#include <string>
#include <variant>

using Value = ii::json::Value;
static void check(bool value) { if (!value) throw std::runtime_error("Agent assertion failed"); }
static const Value& field(const Value& value, const char* name) {
    const auto* object = std::get_if<Value::Object>(&value.storage());
    if (!object || !object->contains(name)) throw std::runtime_error(std::string("Missing field: ") + name);
    return object->at(name);
}
static std::string text(const Value& value) { return std::get<std::string>(value.storage()); }
static Value request(CalendarAgent& agent, const std::string& line) {
    auto reply = agent.handle(line);
    check(reply.has_value());
    auto parsed = ii::json::parse(*reply);
    check(parsed.has_value());
    return std::move(*parsed);
}
static const Value& data(const Value& reply) { return field(field(reply, "result"), "structuredContent"); }

// The real-workspace route receives its storage from the host and must expose
// the same objects as the GUI, rather than silently opening a fresh session.
static void sharedWorkspace() {
    auto workspace = std::make_shared<CalendarWorkspace>("daymark-local");
    const auto calendar = workspace->createCalendar("Personal");
    CalendarAgent agent({}, [workspace] { return workspace; });
    (void)request(agent, R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})");
    (void)agent.handle(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
    const auto opened = request(agent, R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"calendar.open_daymark","arguments":{}}})");
    check(text(field(data(opened), "scope")) == "daymark");
    const auto list = request(agent, R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"calendar.list","arguments":{}}})");
    check(std::get<Value::Array>(field(data(list), "calendars").storage()).size() == 1);
    const auto created = request(agent, R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"event.create","arguments":{"calendarId":"calendar-1","title":"Agent item","start":"2026-11-26T10:00:00Z","end":"2026-11-26T11:00:00Z"}}})");
    check(text(field(data(created), "calendarId")) == calendar.id && workspace->allEvents().size() == 1);
}

// The OS boundary is injected: listing tools must not read system accounts,
// and an explicit request must preserve the access and completeness limits.
static void internetAccounts() {
    int reads = 0;
    CalendarAgent agent([&] {
        ++reads;
        return InternetAccountsSnapshot{{
            {"first-id", "example.first", true, "Personal", "first@example.test"},
            {"second-id", "example.second", false, "protected name", "protected@example.test"}
        }};
    });
    (void)request(agent, R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})");
    check(!agent.handle(R"({"jsonrpc":"2.0","method":"notifications/initialized"})").has_value());
    const auto listed = request(agent, R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})");
    const auto& advertised = std::get<Value::Array>(field(field(listed,"result"),"tools").storage());
    check(std::ranges::any_of(advertised, [](const auto& tool) { return text(field(tool,"name")) == "system.internet_accounts.list"; }));
    check(reads == 0);
    const auto reply = request(agent, R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"system.internet_accounts.list","arguments":{}}})");
    const auto& snapshot = data(reply);
    check(reads == 1 && text(field(snapshot,"scope")) == "os_visible" && !std::get<bool>(field(snapshot,"complete").storage()));
    const auto& accounts = std::get<Value::Array>(field(snapshot,"accounts").storage());
    check(accounts.size() == 2 && text(field(accounts[0],"identifier")) == "first-id" &&
          text(field(accounts[0],"typeIdentifier")) == "example.first" && text(field(accounts[0],"username")) == "first@example.test");
    check(!std::get<bool>(field(accounts[1],"accessGranted").storage()) &&
          field(accounts[1],"displayName").kind() == ii::json::ValueKind::null &&
          field(accounts[1],"username").kind() == ii::json::ValueKind::null);
    check(!text(field(snapshot,"limitation")).empty());
    const auto invalid = request(agent, R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"system.internet_accounts.list","arguments":{"includeCredentials":true}}})");
    check(std::get<bool>(field(field(invalid,"result"),"isError").storage()) && reads == 1);

    CalendarAgent empty([] { return InternetAccountsSnapshot{}; });
    (void)request(empty, R"({"jsonrpc":"2.0","id":7,"method":"initialize","params":{}})");
    (void)empty.handle(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
    const auto emptyReply = request(empty, R"({"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"system.internet_accounts.list","arguments":{}}})");
    check(std::get<Value::Array>(field(data(emptyReply),"accounts").storage()).empty() &&
          !std::get<bool>(field(data(emptyReply),"complete").storage()));

    CalendarAgent unavailable([]() -> InternetAccountsSnapshot { throw std::runtime_error("Account service unavailable"); });
    (void)request(unavailable, R"({"jsonrpc":"2.0","id":4,"method":"initialize","params":{}})");
    (void)unavailable.handle(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
    const auto failure = request(unavailable, R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"system.internet_accounts.list","arguments":{}}})");
    check(std::get<bool>(field(field(failure,"result"),"isError").storage()) && text(field(data(failure),"error")).find("unavailable") != std::string::npos);

    CalendarAgent noReader;
    (void)request(noReader, R"({"jsonrpc":"2.0","id":9,"method":"initialize","params":{}})");
    (void)noReader.handle(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
    const auto unsupported = request(noReader, R"({"jsonrpc":"2.0","id":10,"method":"tools/call","params":{"name":"system.internet_accounts.list","arguments":{}}})");
    check(std::get<bool>(field(field(unsupported,"result"),"isError").storage()));
}

int main() {
    sharedWorkspace();
    internetAccounts();
    CalendarAgent agent;
    auto premature = request(agent, R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})");
    check(std::get<std::int64_t>(field(field(premature,"error"),"code").storage()) == -32002);
    auto initialized = request(agent, R"({"jsonrpc":"2.0","id":2,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"test","version":"1"}}})");
    check(text(field(field(initialized,"result"),"protocolVersion")) == "2025-11-25");
    check(!agent.handle(R"({"jsonrpc":"2.0","method":"notifications/initialized"})").has_value());
    auto tools = request(agent, R"({"jsonrpc":"2.0","id":3,"method":"tools/list"})");
    check(std::get<Value::Array>(field(field(tools,"result"),"tools").storage()).size() == 31);
    auto denied = request(agent, R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"calendar.list","arguments":{}}})");
    check(std::get<bool>(field(field(denied,"result"),"isError").storage()));
    auto opened = request(agent, R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"calendar.open_local","arguments":{"owner":"  owner  ","timeZone":"Asia/Seoul","today":"2026-11-06"}}})");
    check(text(field(data(opened),"owner")) == "owner" && !std::get<bool>(field(data(opened),"verified").storage()));
    auto ephemeralBackup = request(agent, R"({"jsonrpc":"2.0","id":50,"method":"tools/call","params":{"name":"calendar.backup","arguments":{"path":"/tmp/ephemeral.daymark"}}})");
    check(std::get<bool>(field(field(ephemeralBackup,"result"),"isError").storage()));
    auto preferences = request(agent, R"({"jsonrpc":"2.0","id":30,"method":"tools/call","params":{"name":"preferences.view.set","arguments":{"weekStart":7,"combineIdenticalEvents":true,"showAdditionalTimeZone":true,"additionalTimeZone":"UTC","showFavoriteTimeZones":true,"favoriteTimeZones":["America/New_York","UTC"],"customWeekNumberStart":true,"customWeekStartMonth":1,"customWeekStartDay":1}}})");
    check(std::get<bool>(field(data(preferences),"customWeekNumberStart").storage()) && std::get<bool>(field(data(preferences),"combineIdenticalEvents").storage()) &&
          std::get<bool>(field(data(preferences),"showAdditionalTimeZone").storage()) &&
          text(field(data(preferences),"additionalTimeZone")) == "UTC" && std::get<Value::Array>(field(data(preferences),"favoriteTimeZones").storage()).size() == 2);
    auto invalidPreferences = request(agent, R"({"jsonrpc":"2.0","id":31,"method":"tools/call","params":{"name":"preferences.view.set","arguments":{"customWeekStartMonth":2,"customWeekStartDay":29}}})");
    check(std::get<bool>(field(field(invalidPreferences,"result"),"isError").storage()));
    auto removedPreference = request(agent, R"({"jsonrpc":"2.0","id":83,"method":"tools/call","params":{"name":"preferences.view.set","arguments":{"showDeclinedEvents":false}}})");
    check(std::get<bool>(field(field(removedPreference,"result"),"isError").storage()));
    auto retainedPreferences = request(agent, R"({"jsonrpc":"2.0","id":32,"method":"tools/call","params":{"name":"preferences.view.get","arguments":{}}})");
    check(std::get<bool>(field(data(retainedPreferences),"customWeekNumberStart").storage()));
    auto weekend = request(agent, R"({"jsonrpc":"2.0","id":34,"method":"tools/call","params":{"name":"preferences.view.set","arguments":{"weekendDays":48}}})");
    check(std::get<std::int64_t>(field(data(weekend),"weekendDays").storage()) == 48);
    auto invalidWeekend = request(agent, R"({"jsonrpc":"2.0","id":35,"method":"tools/call","params":{"name":"preferences.view.set","arguments":{"weekendDays":128}}})");
    check(std::get<bool>(field(field(invalidWeekend,"result"),"isError").storage()));
    auto weekendView = request(agent, R"({"jsonrpc":"2.0","id":36,"method":"tools/call","params":{"name":"calendar.view","arguments":{"mode":"day","date":"2026-11-27"}}})");
    check(std::get<bool>(field(std::get<Value::Array>(field(data(weekendView),"timeline").storage()).front(),"weekend").storage()));
    auto indicator = request(agent, R"({"jsonrpc":"2.0","id":37,"method":"tools/call","params":{"name":"preferences.view.set","arguments":{"iconDate":false,"statusVisible":false,"statusUpcoming":false,"statusRemaining":true,"statusConference":false,"badgeUpcoming":false}}})");
    check(!std::get<bool>(field(data(indicator),"iconDate").storage()) && !std::get<bool>(field(data(indicator),"statusVisible").storage()) &&
          !std::get<bool>(field(data(indicator),"statusUpcoming").storage()) && std::get<bool>(field(data(indicator),"statusRemaining").storage()) &&
          !std::get<bool>(field(data(indicator),"statusConference").storage()) && !std::get<bool>(field(data(indicator),"badgeUpcoming").storage()));
    auto january = request(agent, R"({"jsonrpc":"2.0","id":33,"method":"tools/call","params":{"name":"calendar.view","arguments":{"mode":"month","date":"2021-01-01"}}})");
    const auto& weeks = std::get<Value::Array>(field(field(data(january),"month"),"weeks").storage());
    check(text(field(weeks.front(),"weekNumber")) == "1" && text(field(weeks.front(),"startDate")) == "2020-12-27");
    auto calendar = request(agent, R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"calendar.create","arguments":{"name":"Work","color":"red"}}})");
    check(text(field(data(calendar),"id")) == "calendar-1" && text(field(data(calendar),"color")) == "red");
    auto createdSet = request(agent, R"({"jsonrpc":"2.0","id":40,"method":"tools/call","params":{"name":"calendar_set.create","arguments":{"name":"Work set"}}})");
    check(text(field(data(createdSet),"id")) == "set-1");
    request(agent, R"({"jsonrpc":"2.0","id":41,"method":"tools/call","params":{"name":"calendar_set.calendar","arguments":{"setId":"set-1","calendarId":"calendar-1","included":true}}})");
    request(agent, R"({"jsonrpc":"2.0","id":42,"method":"tools/call","params":{"name":"calendar_set.task_list","arguments":{"setId":"set-1","calendarId":"calendar-1","included":true}}})");
    auto setDefaults = request(agent, R"({"jsonrpc":"2.0","id":43,"method":"tools/call","params":{"name":"calendar_set.defaults","arguments":{"setId":"set-1","calendarId":"calendar-1","taskListId":"calendar-1"}}})");
    check(text(field(data(setDefaults),"defaultCalendarId")) == "calendar-1");
    auto rule = request(agent, R"({"jsonrpc":"2.0","id":47,"method":"tools/call","params":{"name":"calendar_set.time_rule","arguments":{"setId":"set-1","enabled":true,"weekdays":31,"startMinute":540,"endMinute":1080}}})");
    check(std::get<bool>(field(field(data(rule),"timeRule"),"enabled").storage()));
    auto autoSet = request(agent, R"({"jsonrpc":"2.0","id":48,"method":"tools/call","params":{"name":"calendar_set.evaluate_time","arguments":{"instant":"2026-11-23T00:00:00Z"}}})");
    check(text(field(data(autoSet),"activeId")) == "set-1");
    auto endedSet = request(agent, R"({"jsonrpc":"2.0","id":49,"method":"tools/call","params":{"name":"calendar_set.evaluate_time","arguments":{"instant":"2026-11-23T09:00:00Z"}}})");
    check(text(field(data(endedSet),"activeId")).empty());
    auto activatedSet = request(agent, R"({"jsonrpc":"2.0","id":44,"method":"tools/call","params":{"name":"calendar_set.activate","arguments":{"setId":"set-1"}}})");
    check(text(field(data(activatedSet),"activeId")) == "set-1");
    auto listedSets = request(agent, R"({"jsonrpc":"2.0","id":45,"method":"tools/call","params":{"name":"calendar_set.list","arguments":{}}})");
    check(std::get<Value::Array>(field(data(listedSets),"sets").storage()).size() == 1);
    auto invalidColor = request(agent, R"({"jsonrpc":"2.0","id":26,"method":"tools/call","params":{"name":"calendar.create","arguments":{"name":"Invalid","color":"unknown"}}})");
    check(std::get<bool>(field(field(invalidColor,"result"),"isError").storage()));
    auto event = request(agent, R"({"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"event.create","arguments":{"calendarId":"calendar-1","title":"Planning","start":"2026-11-06 09:30","end":"2026-11-06 10:30"}}})");
    check(text(field(data(event),"id")) == "event-1");
    auto free = request(agent, R"({"jsonrpc":"2.0","id":24,"method":"tools/call","params":{"name":"calendar.find_free_time","arguments":{"date":"2026-11-06","notBefore":"2026-11-05T15:00:00Z"}}})");
    const auto& candidates = std::get<Value::Array>(field(data(free),"candidates").storage());
    check(!candidates.empty() && text(field(data(free),"scope")) == "local");
    for (const auto& candidate : candidates)
        check(!(text(field(candidate,"start")) < "2026-11-06T01:30:00Z" && text(field(candidate,"end")) > "2026-11-06T00:30:00Z"));
    auto edited = request(agent, R"({"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"event.update","arguments":{"id":"event-1","calendarId":"calendar-1","title":"Updated","start":"2026-11-06 09:30","end":"2026-11-06 10:30"}}})");
    check(text(field(data(edited),"title")) == "Updated");
    auto hide = request(agent, R"({"jsonrpc":"2.0","id":54,"method":"tools/call","params":{"name":"item.set_hidden","arguments":{"id":"event-1","hidden":true}}})");
    check(std::get<bool>(field(data(hide),"hidden").storage()));
    auto hiddenFree = request(agent, R"({"jsonrpc":"2.0","id":60,"method":"tools/call","params":{"name":"calendar.find_free_time","arguments":{"date":"2026-11-06","notBefore":"2026-11-05T15:00:00Z"}}})");
    const auto& hiddenCandidates = std::get<Value::Array>(field(data(hiddenFree),"candidates").storage());
    check(hiddenCandidates.size() == candidates.size());
    for (std::size_t i = 0; i < candidates.size(); ++i)
        check(text(field(hiddenCandidates[i],"start")) == text(field(candidates[i],"start")) &&
              text(field(hiddenCandidates[i],"end")) == text(field(candidates[i],"end")));
    auto filteredView = request(agent, R"({"jsonrpc":"2.0","id":55,"method":"tools/call","params":{"name":"calendar.view","arguments":{"mode":"day","date":"2026-11-06"}}})");
    check(std::get<Value::Array>(field(data(filteredView),"agenda").storage()).empty());
    auto reveal = request(agent, R"({"jsonrpc":"2.0","id":56,"method":"tools/call","params":{"name":"preferences.view.set","arguments":{"showHiddenItems":true,"showLocationMaps":true}}})");
    check(std::get<bool>(field(data(reveal),"showHiddenItems").storage()) && std::get<bool>(field(data(reveal),"showLocationMaps").storage()));
    auto revealedView = request(agent, R"({"jsonrpc":"2.0","id":57,"method":"tools/call","params":{"name":"calendar.view","arguments":{"mode":"day","date":"2026-11-06"}}})");
    const auto& revealedAgenda = std::get<Value::Array>(field(data(revealedView),"agenda").storage());
    check(revealedAgenda.size() == 1 && std::get<bool>(field(revealedAgenda.front(),"hidden").storage()));
    request(agent, R"({"jsonrpc":"2.0","id":58,"method":"tools/call","params":{"name":"item.set_hidden","arguments":{"id":"event-1","hidden":false}}})");
    request(agent, R"({"jsonrpc":"2.0","id":59,"method":"tools/call","params":{"name":"preferences.view.set","arguments":{"showHiddenItems":false}}})");
    auto badge = request(agent, R"({"jsonrpc":"2.0","id":61,"method":"tools/call","params":{"name":"event.set_badge","arguments":{"id":"event-1","badge":"☕️"}}})");
    check(text(field(data(badge),"badge")) == "☕️");
    auto badgedView = request(agent, R"({"jsonrpc":"2.0","id":62,"method":"tools/call","params":{"name":"calendar.view","arguments":{"mode":"day","date":"2026-11-06"}}})");
    check(text(field(std::get<Value::Array>(field(data(badgedView),"agenda").storage()).front(),"badge")) == "☕️");
    request(agent, R"({"jsonrpc":"2.0","id":63,"method":"tools/call","params":{"name":"preferences.view.set","arguments":{"showEmojiBadges":false}}})");
    auto unbadgedView = request(agent, R"({"jsonrpc":"2.0","id":64,"method":"tools/call","params":{"name":"calendar.view","arguments":{"mode":"day","date":"2026-11-06"}}})");
    check(text(field(std::get<Value::Array>(field(data(unbadgedView),"agenda").storage()).front(),"badge")).empty());
    request(agent, R"({"jsonrpc":"2.0","id":65,"method":"tools/call","params":{"name":"event.set_badge","arguments":{"id":"event-1","badge":""}}})");
    request(agent, R"({"jsonrpc":"2.0","id":66,"method":"tools/call","params":{"name":"preferences.view.set","arguments":{"showEmojiBadges":true}}})");
    auto view = request(agent, R"({"jsonrpc":"2.0","id":9,"method":"tools/call","params":{"name":"calendar.view","arguments":{"mode":"day","date":"2026-11-06"}}})");
    const auto& agenda = std::get<Value::Array>(field(data(view),"agenda").storage());
    check(agenda.size() == 1 && text(field(agenda.front(),"title")) == "Updated");
    check(text(field(data(view),"mode")) == "day");
    const auto& extraHours = std::get<Value::Array>(field(data(view),"additionalTimeZoneHours").storage());
    check(text(field(data(view),"additionalTimeZone")) == "UTC" && extraHours.size() == 24 &&
          text(field(extraHours.front(),"label")).find("15:00") != std::string::npos);
    auto removedSet = request(agent, R"({"jsonrpc":"2.0","id":46,"method":"tools/call","params":{"name":"calendar_set.remove","arguments":{"setId":"set-1"}}})");
    check(text(field(data(removedSet),"activeId")).empty());
    const auto& days = std::get<Value::Array>(field(data(view),"timeline").storage());
    check(days.size() == 1 && text(field(days.front(),"date")) == "2026-11-06");
    const auto& month = field(data(view),"month");
    check(std::get<Value::Array>(field(month,"days").storage()).size() == 42);
    check(std::get<Value::Array>(field(data(view),"yearMonths").storage()).size() == 12);
    auto series = request(agent, R"({"jsonrpc":"2.0","id":20,"method":"tools/call","params":{"name":"event.create","arguments":{"calendarId":"calendar-1","title":"Series","start":"2026-11-06T00:00:00Z","end":"2026-11-06T01:00:00Z","repeat":"daily"}}})");
    const auto seriesId = text(field(data(series),"id"));
    auto occurrence = request(agent, R"({"jsonrpc":"2.0","id":21,"method":"tools/call","params":{"name":"event.update","arguments":{"id":"event-2","calendarId":"calendar-1","title":"Only one","start":"2026-11-07T02:00:00Z","end":"2026-11-07T03:00:00Z","occurrenceStart":"2026-11-07T00:00:00Z"}}})");
    check(seriesId == "event-2" && text(field(data(occurrence),"id")) != seriesId && text(field(data(occurrence),"title")) == "Only one");
    auto unsupportedOccurrence = request(agent, R"({"jsonrpc":"2.0","id":22,"method":"tools/call","params":{"name":"event.update","arguments":{"id":"event-2","calendarId":"calendar-1","title":"Changed","start":"2026-11-08T02:00:00Z","end":"2026-11-08T03:00:00Z","occurrenceStart":"2026-11-08T00:00:00Z","location":"Ignored studio"}}})");
    check(std::get<bool>(field(field(unsupportedOccurrence,"result"),"isError").storage()));
    auto emptyOccurrence = request(agent, R"({"jsonrpc":"2.0","id":23,"method":"tools/call","params":{"name":"event.update","arguments":{"id":"event-2","calendarId":"calendar-1","title":"Do not overwrite series","start":"2026-11-06T00:00:00Z","end":"2026-11-06T01:00:00Z","occurrenceStart":""}}})");
    check(std::get<bool>(field(field(emptyOccurrence,"result"),"isError").storage()));
    auto favoriteTimes = request(agent, R"({"jsonrpc":"2.0","id":52,"method":"tools/call","params":{"name":"event.favorite_times","arguments":{"id":"event-2","occurrenceStart":"2026-11-08T00:00:00Z"}}})");
    const auto& converted = std::get<Value::Array>(field(data(favoriteTimes),"times").storage());
    check(converted.size() == 2 && text(field(converted.front(),"timeZone")) == "America/New_York" &&
          text(field(converted.front(),"start")).find("2026-11-07 19:00") != std::string::npos);
    auto missingFavoriteOccurrence = request(agent, R"({"jsonrpc":"2.0","id":53,"method":"tools/call","params":{"name":"event.favorite_times","arguments":{"id":"event-2","occurrenceStart":"2026-11-07T00:00:00Z"}}})");
    check(std::get<bool>(field(field(missingFavoriteOccurrence,"result"),"isError").storage()));
    auto duplicate = request(agent, R"({"jsonrpc":"2.0","id":50,"method":"tools/call","params":{"name":"event.create","arguments":{"calendarId":"calendar-1","title":"Updated","start":"2026-11-06 09:30","end":"2026-11-06 10:30"}}})");
    auto grouped = request(agent, R"({"jsonrpc":"2.0","id":51,"method":"tools/call","params":{"name":"calendar.view","arguments":{"mode":"day","date":"2026-11-06"}}})");
    const auto& groupedAgenda = std::get<Value::Array>(field(data(grouped),"agenda").storage());
    const auto groupedItem = std::ranges::find_if(groupedAgenda, [](const auto& item) { return text(field(item, "title")) == "Updated"; });
    check(groupedItem != groupedAgenda.end() && std::get<Value::Array>(field(*groupedItem,"copies").storage()).size() == 2 &&
          text(field(data(duplicate),"id")) != text(field(*groupedItem,"id")));
    auto ambiguousDelete = request(agent, R"({"jsonrpc":"2.0","id":70,"method":"tools/call","params":{"name":"event.delete","arguments":{"id":"event-2"}}})");
    check(std::get<bool>(field(field(ambiguousDelete,"result"),"isError").storage()));
    auto deleteOccurrence = request(agent, R"({"jsonrpc":"2.0","id":71,"method":"tools/call","params":{"name":"event.delete","arguments":{"id":"event-2","occurrenceStart":"2026-11-08T00:00:00Z"}}})");
    check(std::get<bool>(field(data(deleteOccurrence),"deleted").storage()));
    auto missingDeletedOccurrence = request(agent, R"({"jsonrpc":"2.0","id":72,"method":"tools/call","params":{"name":"event.favorite_times","arguments":{"id":"event-2","occurrenceStart":"2026-11-08T00:00:00Z"}}})");
    check(std::get<bool>(field(field(missingDeletedOccurrence,"result"),"isError").storage()));
    auto deleteOne = request(agent, R"({"jsonrpc":"2.0","id":73,"method":"tools/call","params":{"name":"event.delete","arguments":{"id":"event-1"}}})");
    check(std::get<bool>(field(data(deleteOne),"deleted").storage()));
    auto deleteAgain = request(agent, R"({"jsonrpc":"2.0","id":74,"method":"tools/call","params":{"name":"event.delete","arguments":{"id":"event-1"}}})");
    check(std::get<bool>(field(field(deleteAgain,"result"),"isError").storage()));
    auto conflictingScope = request(agent, R"({"jsonrpc":"2.0","id":75,"method":"tools/call","params":{"name":"event.delete","arguments":{"id":"event-2","scope":"series","occurrenceStart":"2026-11-09T00:00:00Z"}}})");
    check(std::get<bool>(field(field(conflictingScope,"result"),"isError").storage()));
    auto deleteSeries = request(agent, R"({"jsonrpc":"2.0","id":76,"method":"tools/call","params":{"name":"event.delete","arguments":{"id":"event-2","scope":"series"}}})");
    check(std::get<bool>(field(data(deleteSeries),"deleted").storage()));
    auto afterSeries = request(agent, R"({"jsonrpc":"2.0","id":77,"method":"tools/call","params":{"name":"event.list","arguments":{"calendarId":"calendar-1"}}})");
    const auto& retained = std::get<Value::Array>(field(data(afterSeries),"events").storage());
    check(std::ranges::any_of(retained, [&](const auto& item) { return text(field(item,"id")) == text(field(data(occurrence),"id")); }));
    auto recurringTask = request(agent, R"({"jsonrpc":"2.0","id":78,"method":"tools/call","params":{"name":"event.create","arguments":{"calendarId":"calendar-1","title":"Daily task","start":"2026-11-06T00:00:00Z","end":"2026-11-06T01:00:00Z","task":true,"repeat":"daily"}}})");
    const auto taskSeriesId = text(field(data(recurringTask),"id"));
    auto doneTask = request(agent, std::string(R"({"jsonrpc":"2.0","id":79,"method":"tools/call","params":{"name":"task.set_completed","arguments":{"id":")") + taskSeriesId + R"(","completed":true,"occurrenceStart":"2026-11-07T00:00:00Z"}}})");
    check(text(field(data(doneTask),"id")) != taskSeriesId && std::get<bool>(field(data(doneTask),"completed").storage()));
    auto taskEvents = request(agent, R"({"jsonrpc":"2.0","id":80,"method":"tools/call","params":{"name":"event.list","arguments":{"calendarId":"calendar-1"}}})");
    const auto& tasks = std::get<Value::Array>(field(data(taskEvents),"events").storage());
    const auto sourceTask = std::ranges::find_if(tasks, [&](const auto& item) { return text(field(item,"id")) == taskSeriesId; });
    check(sourceTask != tasks.end() && !std::get<bool>(field(*sourceTask,"completed").storage()));
    auto personal = request(agent, R"({"jsonrpc":"2.0","id":81,"method":"tools/call","params":{"name":"event.create","arguments":{"calendarId":"calendar-1","title":"Personal task","start":"2026-11-06T10:00:00Z","end":"2026-11-06T11:00:00Z","task":true,"priority":3,"progress":40,"deadline":"2026-11-08T10:00:00Z","tags":["study","home"],"url":"https://example.com/notes","repeat":"weekly","repeatInterval":2,"repeatCount":4}}})");
    check(std::get<std::int64_t>(field(data(personal),"priority").storage()) == 3 &&
          std::get<std::int64_t>(field(data(personal),"progress").storage()) == 40 &&
          text(field(data(personal),"deadline")) == "2026-11-08T10:00:00Z" &&
          std::get<Value::Array>(field(data(personal),"tags").storage()).size() == 2 &&
          text(field(data(personal),"url")) == "https://example.com/notes" &&
          std::get<std::int64_t>(field(data(personal),"repeatInterval").storage()) == 2);
    auto invitation = request(agent, R"({"jsonrpc":"2.0","id":82,"method":"tools/call","params":{"name":"event.create","arguments":{"calendarId":"calendar-1","title":"Do not invite","start":"2026-11-06T10:00:00Z","end":"2026-11-06T11:00:00Z","invitees":["guest@example.test"]}}})");
    check(std::get<bool>(field(field(invitation,"result"),"isError").storage()));
    auto closed = request(agent, R"({"jsonrpc":"2.0","id":10,"method":"tools/call","params":{"name":"calendar.close_local","arguments":{}}})");
    check(std::get<bool>(field(data(closed),"closed").storage()));
    auto after = request(agent, R"({"jsonrpc":"2.0","id":11,"method":"tools/call","params":{"name":"calendar.list","arguments":{}}})");
    check(std::get<bool>(field(field(after,"result"),"isError").storage()));
    auto malformed = request(agent, "{");
    check(std::get<std::int64_t>(field(field(malformed,"error"),"code").storage()) == -32700);
    auto invalid = request(agent, R"({"jsonrpc":true,"id":12,"method":"ping"})");
    check(std::get<std::int64_t>(field(field(invalid,"error"),"code").storage()) == -32600);
    auto nullArgs = request(agent, R"({"jsonrpc":"2.0","id":13,"method":"tools/call","params":{"name":"calendar.list","arguments":null}})");
    check(std::get<bool>(field(field(nullArgs,"result"),"isError").storage()));
    std::istringstream input(std::string(256 * 1024 + 5, 'x') + "\n" +
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"test","version":"1"}}})" "\n" +
        R"({"jsonrpc":"2.0","method":"notifications/initialized"})" "\n" +
        R"({"jsonrpc":"2.0","id":2,"method":"ping"})" "\n");
    std::ostringstream output;
    runCalendarAgent(input, output);
    std::istringstream replies(output.str());
    std::string reply;
    int lines = 0;
    while (std::getline(replies, reply)) { check(ii::json::parse(reply).has_value()); ++lines; }
    check(lines == 3);
}
