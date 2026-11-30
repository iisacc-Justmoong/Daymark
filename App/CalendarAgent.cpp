#include "CalendarAgent.h"
#include "CalendarAvailability.h"
#include "CalendarPresentation.h"
#include "CalendarAdditionalTimeZone.h"
#include "CalendarSetSchedule.h"
#include "CalendarWorkspace.h"
#include "CalendarIcs.h"
#include <iiJson>
#include <algorithm>
#include <array>
#include <cstdint>
#include <istream>
#include <limits>
#include <ostream>
#include <stdexcept>
#include <utility>
#include <variant>

namespace {
using Value = ii::json::Value;
using Object = Value::Object;
using Array = Value::Array;
Value object(Object value) { return Value(std::move(value)); }
Value array(Array value) { return Value(std::move(value)); }
const Value& member(const Value& value, std::string_view key) {
    static const Value absent;
    const auto* fields = std::get_if<Object>(&value.storage());
    if (!fields) return absent;
    auto it = fields->find(key);
    return it == fields->end() ? absent : it->second;
}
std::string stringValue(const Value& value) {
    if (const auto* result = std::get_if<std::string>(&value.storage())) return *result;
    throw std::invalid_argument("Expected a string argument");
}
std::string optionalString(const Value& value, std::string_view key, std::string fallback = {}) {
    const auto& item = member(value, key);
    return item.kind() == ii::json::ValueKind::null ? std::move(fallback) : stringValue(item);
}
bool optionalBool(const Value& value, std::string_view key, bool fallback) {
    const auto& item = member(value, key);
    if (item.kind() == ii::json::ValueKind::null) return fallback;
    if (const auto* result = std::get_if<bool>(&item.storage())) return *result;
    throw std::invalid_argument("Expected a boolean argument");
}
// Narrow only after checking both JSON integer variants; rejecting overflow
// preserves the previous complete preference snapshot.
int optionalInt(const Value& value, std::string_view key, int fallback) {
    const auto& item = member(value, key);
    if (item.kind() == ii::json::ValueKind::null) return fallback;
    if (const auto* result = std::get_if<std::int64_t>(&item.storage())) {
        if (*result >= (std::numeric_limits<int>::min)() && *result <= (std::numeric_limits<int>::max)()) return static_cast<int>(*result);
    } else if (const auto* result = std::get_if<std::uint64_t>(&item.storage())) {
        if (*result <= static_cast<std::uint64_t>((std::numeric_limits<int>::max)())) return static_cast<int>(*result);
    }
    throw std::invalid_argument("Integer argument is outside the supported range");
}
std::string encode(const Value& value) {
    auto text = ii::json::stringify(value);
    if (!text) throw std::runtime_error("Cannot encode protocol response");
    return std::move(*text);
}
Value response(Value id, Value result) {
    return object({{"jsonrpc", Value("2.0")}, {"id", std::move(id)}, {"result", std::move(result)}});
}
Value error(Value id, int code, std::string message) {
    return object({{"jsonrpc", Value("2.0")}, {"id", std::move(id)},
                   {"error", object({{"code", Value(code)}, {"message", Value(std::move(message))}})}});
}
Value toolResult(Value result, bool failed = false) {
    auto content = array({object({{"type", Value("text")}, {"text", Value(encode(result))}})});
    Object fields{{"content", std::move(content)}, {"structuredContent", std::move(result)}};
    if (failed) fields.emplace("isError", Value(true));
    return object(std::move(fields));
}
Value toolFailure(std::string message) { return toolResult(object({{"error", Value(std::move(message))}}), true); }

struct ToolDefinition {
    const char* name;
    const char* description;
    std::vector<std::pair<const char*, const char*>> properties;
    std::vector<const char*> required;
};

// Keep the event creation and editing schemas in sync as their fields evolve.
ToolDefinition eventDefinition(const char* name, const char* description, bool editing) {
    ToolDefinition result{name, description,
        {{"calendarId","string"},{"title","string"},{"start","string"},{"end","string"},{"zone","string"},
         {"location","string"},{"notes","string"},{"allDay","boolean"},{"task","boolean"},{"busy","boolean"},
         {"priority","integer"},{"progress","integer"},{"deadline","string"},{"tags","array"},{"url","string"},
         {"repeat","string"},{"repeatInterval","integer"},{"repeatCount","integer"},{"alertMinutes","integer"},
         {"linkedWorkName","string"},{"linkedWorkUrl","string"}},
        {"calendarId","title","start","end"}};
    if (editing) {
        result.properties.emplace_back("id", "string");
        result.properties.emplace_back("occurrenceStart", "string");
        result.required.push_back("id");
    }
    return result;
}

ToolDefinition viewPreferencesDefinition() {
    return {"preferences.view.set", "Update view preferences in the selected Daymark or ephemeral workspace.",
        {{"weekStart","integer"},{"weekDays","integer"},{"monthWeeks","integer"},{"agendaDays","integer"},
         {"dayStartHour","integer"},{"dayEndHour","integer"},{"visibleHours","integer"},{"eventTextSize","integer"},{"weekendDays","integer"},
         {"weekStartsOnSelectedDay","boolean"},{"showEventEndTimes","boolean"},{"showTasksInCalendar","boolean"},
         {"showCompletedTasks","boolean"},{"showWeekNumbers","boolean"},{"dimPastDays","boolean"},
         {"multiDayInAllDayArea","boolean"},{"combineIdenticalEvents","boolean"},{"showHiddenItems","boolean"},{"showEmojiBadges","boolean"},{"showLocationMaps","boolean"},{"organizeTasksByList","boolean"},{"overrideDisplayTimeZone","boolean"},
         {"iconDate","boolean"},{"statusVisible","boolean"},{"statusUpcoming","boolean"},{"statusRemaining","boolean"},{"statusConference","boolean"},{"badgeUpcoming","boolean"},
         {"displayTimeZone","string"},{"showAdditionalTimeZone","boolean"},{"additionalTimeZone","string"},
         {"showFavoriteTimeZones","boolean"},{"favoriteTimeZones","array"},{"customWeekNumberStart","boolean"},{"customWeekStartMonth","integer"},
         {"customWeekStartDay","integer"}}, {}};
}

const std::vector<ToolDefinition>& definitions() {
    static const std::vector<ToolDefinition> result{
        {"system.internet_accounts.list", "Read OS-visible Internet Accounts metadata without reading credentials; the list may be incomplete.", {}, {}},
        {"calendar.open_local", "Open an unverified, ephemeral local session.", {{"owner","string"},{"timeZone","string"},{"today","string"}}, {"owner"}},
        {"calendar.open_daymark", "Open the user's durable Daymark calendars; connected accounts are not exposed.", {{"timeZone","string"},{"today","string"}}, {}},
        {"calendar.close_local", "Close the current session; durable calendars are retained.", {}, {}},
        {"calendar.create", "Create a calendar in the local session with an optional LVUI color name.", {{"name","string"},{"color","string"}}, {"name"}},
        {"calendar.list", "List local calendars.", {}, {}},
        {"calendar.backup", "Write the durable Daymark workspace to a new absolute file; never overwrites.", {{"path","string"}}, {"path"}},
        {"calendar.ics.preview", "Validate an ICS file without importing; unsupported data is an error.", {{"path","string"},{"timeZone","string"}}, {"path"}},
        {"calendar.ics.import", "Atomically import a validated ICS file into one Daymark calendar.", {{"path","string"},{"calendarId","string"},{"timeZone","string"}}, {"path","calendarId"}},
        {"calendar.ics.export", "Export one Daymark calendar to a new ICS file; never overwrites.", {{"path","string"},{"calendarId","string"}}, {"path","calendarId"}},
        {"calendar.find_free_time", "Find representative 90-minute slots in this local session's week.", {{"date","string"},{"notBefore","string"}}, {"date"}},
        {"preferences.view.get", "Read view preferences in the selected workspace.", {}, {}},
        viewPreferencesDefinition(),
        {"calendar_set.list", "List calendar sets in the selected workspace.", {}, {}},
        {"calendar_set.create", "Create a local calendar set.", {{"name","string"}}, {"name"}},
        {"calendar_set.activate", "Select a set, or use an empty ID to show all sources.", {{"setId","string"}}, {"setId"}},
        {"calendar_set.calendar", "Include or exclude one local calendar in a set.", {{"setId","string"},{"calendarId","string"},{"included","boolean"}}, {"setId","calendarId","included"}},
        {"calendar_set.task_list", "Include or exclude a local calendar's task list in a set.", {{"setId","string"},{"calendarId","string"},{"included","boolean"}}, {"setId","calendarId","included"}},
        {"calendar_set.defaults", "Change a set's local default calendar or task list; an empty value clears it.", {{"setId","string"},{"calendarId","string"},{"taskListId","string"}}, {"setId"}},
        {"calendar_set.time_rule", "Configure a set's wall-clock activation rule.", {{"setId","string"},{"enabled","boolean"},{"weekdays","integer"},{"startMinute","integer"},{"endMinute","integer"}}, {"setId"}},
        {"calendar_set.evaluate_time", "Evaluate set schedules at the supplied RFC 3339 instant in the display time zone.", {{"instant","string"}}, {"instant"}},
        {"calendar_set.remove", "Remove set metadata while preserving calendars and items.", {{"setId","string"}}, {"setId"}},
        eventDefinition("event.create", "Create a personal event or task with optional priority, tags, progress, deadline, repeat and reference links.", false),
        eventDefinition("event.update", "Update an event or task; occurrenceStart changes only one local recurrence.", true),
        {"event.delete", "Delete one local item, one recurring occurrence, or a series explicitly; detached items remain.", {{"id","string"},{"occurrenceStart","string"},{"scope","string"}}, {"id"}},
        {"event.list", "List events in a local calendar.", {{"calendarId","string"}}, {"calendarId"}},
        {"event.favorite_times", "Convert one timed occurrence into this session's favorite time zones.", {{"id","string"},{"occurrenceStart","string"}}, {"id"}},
        {"item.set_hidden", "Hide or reveal one local item or exact recurring occurrence without changing its source.", {{"id","string"},{"occurrenceStart","string"},{"hidden","boolean"}}, {"id","hidden"}},
        {"event.set_badge", "Assign or clear a device-local badge for one event occurrence.", {{"id","string"},{"occurrenceStart","string"},{"badge","string"}}, {"id","badge"}},
        {"task.set_completed", "Complete a local task or one occurrence; without occurrenceStart a recurring source changes as a series.", {{"id","string"},{"completed","boolean"},{"occurrenceStart","string"}}, {"id","completed"}},
        {"calendar.view", "Project a day, week, month or year in the local time zone.", {{"mode","string"},{"date","string"}}, {}}
    };
    return result;
}
Value toolList() {
    Array tools;
    for (const auto& item : definitions()) {
        Object properties;
        for (const auto& [name, type] : item.properties) {
            Object shape{{"type", Value(type)}};
            const std::string_view key = name;
            if (key == "tags" || key == "favoriteTimeZones") shape.emplace("items", object({{"type", Value("string")}}));
            if (key == "alertMinutes") shape.emplace("description", Value("Minutes before start, 0 through 1440. Use -1 to clear."));
            if (key == "color") {
                Array colors{Value("automatic")};
                for (const auto& color : calendarColorOptions) colors.emplace_back(std::string(color.id));
                shape.emplace("enum", array(std::move(colors)));
            }
            if (key == "repeat") shape.emplace("enum", array({Value("none"), Value("daily"), Value("weekly"), Value("monthly"), Value("yearly")}));
            properties.emplace(name, object(std::move(shape)));
        }
        Array required;
        for (const auto* name : item.required) required.emplace_back(name);
        auto schema = object({{"type", Value("object")}, {"properties", object(std::move(properties))},
                              {"required", array(std::move(required))}, {"additionalProperties", Value(false)}});
        tools.push_back(object({{"name", Value(item.name)}, {"description", Value(item.description)}, {"inputSchema", std::move(schema)}}));
    }
    return object({{"tools", array(std::move(tools))}});
}

// Validate the new metadata types before invoking any mutating workspace method.
bool accepts(std::string_view type, const Value& value) {
    if (type == "boolean") return std::holds_alternative<bool>(value.storage());
    if (type == "integer")
        return std::holds_alternative<std::int64_t>(value.storage()) || std::holds_alternative<std::uint64_t>(value.storage());
    if (type == "array") {
        const auto* values = std::get_if<Array>(&value.storage());
        return values && std::ranges::all_of(*values, [](const auto& item) {
            return std::holds_alternative<std::string>(item.storage());
        });
    }
    return std::holds_alternative<std::string>(value.storage());
}

void validateArguments(const ToolDefinition& tool, const Value& arguments) {
    const auto* fields = std::get_if<Object>(&arguments.storage());
    if (!fields) throw std::invalid_argument("Tool arguments must be an object");
    for (const auto* required : tool.required)
        if (!fields->contains(required)) throw std::invalid_argument(std::string("Missing argument: ") + required);
    for (const auto& [name, value] : *fields) {
        const auto it = std::find_if(tool.properties.begin(), tool.properties.end(), [&](const auto& prop) { return name == prop.first; });
        if (it == tool.properties.end()) throw std::invalid_argument("Unknown argument: " + name);
        if (!accepts(it->second, value)) throw std::invalid_argument("Invalid argument type: " + name);
    }
}

constexpr std::array<std::string_view, 5> repeatNames{"none", "daily", "weekly", "monthly", "yearly"};

Value eventValue(const iiCalendarIntegration::Event& event) {
    Object fields{{"id", Value(event.id)}, {"calendarId", Value(event.calendarId)}, {"title", Value(event.title)},
                  {"zone", Value(event.zone())}, {"location", Value(event.location.name)}, {"notes", Value(event.description)},
                  {"task", Value(event.kind == iiCalendarIntegration::EventKind::Task)}, {"busy", Value(event.busy)}, {"revision", Value(event.revision)},
                  {"completed", Value(event.status == iiCalendarIntegration::EventStatus::Completed)},
                  {"repeat", Value(std::string(repeatNames.at(static_cast<std::size_t>(event.recurrence.frequency))))},
                  {"alertMinutes", Value(event.alarms.empty() ? -1 : event.alarms.front().beforeStart.seconds() / 60)},
                  {"url", Value(event.url)}, {"priority", Value(static_cast<std::int64_t>(event.priority))},
                  {"progress", Value(static_cast<std::int64_t>(event.percentComplete))},
                  {"deadline", Value(event.due ? event.due->toString() : "")},
                  {"repeatInterval", Value(static_cast<std::int64_t>(event.recurrence.interval))},
                  {"repeatCount", Value(static_cast<std::int64_t>(event.recurrence.count.value_or(0)))}};
    Array tags;
    for (const auto& tag : event.tags) tags.emplace_back(tag);
    fields.emplace("tags", array(std::move(tags)));
    const auto linked = std::ranges::find_if(event.attachments, [](const auto& item) { return item.id == "linked-work"; });
    fields.emplace("linkedWorkName", Value(linked == event.attachments.end() ? "" : linked->name));
    fields.emplace("linkedWorkUrl", Value(linked == event.attachments.end() ? "" : linked->uri));
    if (const auto* day = std::get_if<iiCalendarIntegration::AllDaySchedule>(&event.schedule)) {
        fields.emplace("allDay", Value(true)); fields.emplace("start", Value(day->start.toString())); fields.emplace("end", Value(day->end.toString()));
    } else if (const auto* timed = std::get_if<iiCalendarIntegration::TimedSchedule>(&event.schedule)) {
        fields.emplace("allDay", Value(false)); fields.emplace("start", Value(timed->range.start.toString())); fields.emplace("end", Value(timed->range.end.toString()));
    }
    return object(std::move(fields));
}
Value displayValue(const CalendarDisplayItem& item) {
    Array copies;
    for (const auto& copy : item.copies)
        copies.push_back(object({{"id", Value(copy.id)}, {"calendarId", Value(copy.calendarId)},
                                 {"calendar", Value(copy.calendar)}, {"occurrenceStart", Value(copy.occurrenceStart)}}));
    return object({{"id", Value(item.id)}, {"calendarId", Value(item.calendarId)}, {"calendar", Value(item.calendar)},
        {"title", Value(item.title)}, {"displayTitle", Value(item.displayTitle)}, {"copies", array(std::move(copies))}, {"start", Value(item.start)}, {"end", Value(item.end)},
        {"allDay", Value(item.allDay)}, {"task", Value(item.task)}, {"selected", Value(item.selected)},
        {"completed", Value(item.completed)}, {"hidden", Value(item.hidden)}, {"badge", Value(item.badge)}, {"occurrenceStart", Value(item.occurrenceStart)}});
}
Value monthValue(const CalendarMonthGrid& month) {
    Array days;
    for (const auto& day : month.days) {
        Array events;
        for (const auto& item : day.events) events.push_back(displayValue(item));
        days.push_back(object({{"date", Value(day.id)}, {"inPeriod", Value(day.inPeriod)}, {"today", Value(day.today)}, {"weekend", Value(day.weekend)},
            {"selected", Value(day.selected)}, {"events", array(std::move(events))}, {"more", Value(day.more)}}));
    }
    Array weeks;
    for (const auto& week : month.weeks)
        weeks.push_back(object({{"startDate", Value(week.id)}, {"weekNumber", Value(week.weekNumber)}}));
    return object({{"title", Value(month.title)}, {"days", array(std::move(days))}, {"weeks", array(std::move(weeks))}});
}

// This protocol representation is a snapshot of display state, never of the
// GUI workspace. Missing fields in an update retain their previous values.
Value viewPreferencesValue(const CalendarViewPreferences& p) {
    Array favorites; for (const auto& zone : p.favoriteTimeZones) favorites.emplace_back(zone);
    return object({{"weekStart",Value(p.weekStart)},{"weekDays",Value(p.weekDays)},{"monthWeeks",Value(p.monthWeeks)},
        {"agendaDays",Value(p.agendaDays)},{"dayStartHour",Value(p.dayStartHour)},{"dayEndHour",Value(p.dayEndHour)},
        {"visibleHours",Value(p.visibleHours)},{"eventTextSize",Value(p.eventTextSize)},{"weekendDays",Value(p.weekendDays)},
        {"weekStartsOnSelectedDay",Value(p.weekStartsOnSelectedDay)},{"showEventEndTimes",Value(p.showEventEndTimes)},
        {"showTasksInCalendar",Value(p.showTasksInCalendar)},{"showCompletedTasks",Value(p.showCompletedTasks)},
        {"showWeekNumbers",Value(p.showWeekNumbers)},{"dimPastDays",Value(p.dimPastDays)},
        {"multiDayInAllDayArea",Value(p.multiDayInAllDayArea)},{"combineIdenticalEvents",Value(p.combineIdenticalEvents)},{"showHiddenItems",Value(p.showHiddenItems)},{"showEmojiBadges",Value(p.showEmojiBadges)},{"showLocationMaps",Value(p.showLocationMaps)},{"organizeTasksByList",Value(p.organizeTasksByList)},
        {"iconDate",Value(p.iconDate)},{"statusVisible",Value(p.statusVisible)},{"statusUpcoming",Value(p.statusUpcoming)},{"statusRemaining",Value(p.statusRemaining)},{"statusConference",Value(p.statusConference)},{"badgeUpcoming",Value(p.badgeUpcoming)},
        {"overrideDisplayTimeZone",Value(p.overrideDisplayTimeZone)},{"displayTimeZone",Value(p.displayTimeZone)},
        {"showAdditionalTimeZone",Value(p.showAdditionalTimeZone)},{"additionalTimeZone",Value(p.additionalTimeZone)},
        {"showFavoriteTimeZones",Value(p.showFavoriteTimeZones)},{"favoriteTimeZones",array(std::move(favorites))},
        {"customWeekNumberStart",Value(p.customWeekNumberStart)},{"customWeekStartMonth",Value(p.customWeekStartMonth)},
        {"customWeekStartDay",Value(p.customWeekStartDay)}});
}
CalendarViewPreferences updatedViewPreferences(const Value& value, CalendarViewPreferences p) {
    p.weekStart=optionalInt(value,"weekStart",p.weekStart); p.weekDays=optionalInt(value,"weekDays",p.weekDays);
    p.monthWeeks=optionalInt(value,"monthWeeks",p.monthWeeks); p.agendaDays=optionalInt(value,"agendaDays",p.agendaDays);
    p.dayStartHour=optionalInt(value,"dayStartHour",p.dayStartHour); p.dayEndHour=optionalInt(value,"dayEndHour",p.dayEndHour);
    p.visibleHours=optionalInt(value,"visibleHours",p.visibleHours); p.eventTextSize=optionalInt(value,"eventTextSize",p.eventTextSize);
    p.weekendDays=optionalInt(value,"weekendDays",p.weekendDays);
    p.weekStartsOnSelectedDay=optionalBool(value,"weekStartsOnSelectedDay",p.weekStartsOnSelectedDay);
    p.showEventEndTimes=optionalBool(value,"showEventEndTimes",p.showEventEndTimes);
    p.showTasksInCalendar=optionalBool(value,"showTasksInCalendar",p.showTasksInCalendar);
    p.showCompletedTasks=optionalBool(value,"showCompletedTasks",p.showCompletedTasks);
    p.showWeekNumbers=optionalBool(value,"showWeekNumbers",p.showWeekNumbers); p.dimPastDays=optionalBool(value,"dimPastDays",p.dimPastDays);
    p.multiDayInAllDayArea=optionalBool(value,"multiDayInAllDayArea",p.multiDayInAllDayArea);
    p.combineIdenticalEvents=optionalBool(value,"combineIdenticalEvents",p.combineIdenticalEvents);
    p.showHiddenItems=optionalBool(value,"showHiddenItems",p.showHiddenItems);
    p.showEmojiBadges=optionalBool(value,"showEmojiBadges",p.showEmojiBadges);
    p.showLocationMaps=optionalBool(value,"showLocationMaps",p.showLocationMaps);
    p.iconDate=optionalBool(value,"iconDate",p.iconDate); p.statusVisible=optionalBool(value,"statusVisible",p.statusVisible);
    p.statusUpcoming=optionalBool(value,"statusUpcoming",p.statusUpcoming); p.statusRemaining=optionalBool(value,"statusRemaining",p.statusRemaining);
    p.statusConference=optionalBool(value,"statusConference",p.statusConference); p.badgeUpcoming=optionalBool(value,"badgeUpcoming",p.badgeUpcoming);
    p.organizeTasksByList=optionalBool(value,"organizeTasksByList",p.organizeTasksByList);
    p.overrideDisplayTimeZone=optionalBool(value,"overrideDisplayTimeZone",p.overrideDisplayTimeZone);
    p.displayTimeZone=optionalString(value,"displayTimeZone",p.displayTimeZone);
    p.showAdditionalTimeZone=optionalBool(value,"showAdditionalTimeZone",p.showAdditionalTimeZone);
    p.additionalTimeZone=optionalString(value,"additionalTimeZone",p.additionalTimeZone);
    p.showFavoriteTimeZones=optionalBool(value,"showFavoriteTimeZones",p.showFavoriteTimeZones);
    if (const auto* favorites = std::get_if<Array>(&member(value,"favoriteTimeZones").storage())) {
        p.favoriteTimeZones.clear();
        for (const auto& item : *favorites) p.favoriteTimeZones.push_back(stringValue(item));
    }
    p.customWeekNumberStart=optionalBool(value,"customWeekNumberStart",p.customWeekNumberStart);
    p.customWeekStartMonth=optionalInt(value,"customWeekStartMonth",p.customWeekStartMonth);
    p.customWeekStartDay=optionalInt(value,"customWeekStartDay",p.customWeekStartDay);
    return p;
}
Value calendarSetValue(const CalendarSet& set) {
    Array calendars, lists;
    for (const auto& id : set.calendarIds) calendars.emplace_back(id);
    for (const auto& item : set.taskLists)
        lists.push_back(object({{"accountId", Value(item.accountId)}, {"listId", Value(item.listId)}, {"name", Value(item.name)}}));
    return object({{"id", Value(set.id)}, {"name", Value(set.name)}, {"calendarIds", array(std::move(calendars))},
        {"taskLists", array(std::move(lists))}, {"defaultCalendarId", Value(set.defaultCalendarId)},
        {"defaultTaskAccountId", Value(set.defaultTaskAccountId)}, {"defaultTaskListId", Value(set.defaultTaskListId)},
        {"timeRule", object({{"enabled",Value(set.timeRule.enabled)},{"weekdays",Value(set.timeRule.weekdays)},
                             {"startMinute",Value(set.timeRule.startMinute)},{"endMinute",Value(set.timeRule.endMinute)}})}});
}
Value calendarSetStateValue(const CalendarSetState& state) {
    Array sets; for (const auto& set : state.sets) sets.push_back(calendarSetValue(set));
    return object({{"activeId", Value(state.activeId)}, {"automaticSetId", Value(state.automaticSetId)}, {"sets", array(std::move(sets))}});
}
const char* modeName(CalendarMode mode) {
    switch (mode) {
    case CalendarMode::Day: return "day";
    case CalendarMode::Week: return "week";
    case CalendarMode::Month: return "month";
    case CalendarMode::Year: return "year";
    }
    throw std::invalid_argument("Invalid calendar mode");
}
CalendarEventDraft draftFrom(const Value& arguments, const std::string& zone) {
    CalendarEventDraft result;
    result.calendarId = stringValue(member(arguments, "calendarId")); result.title = stringValue(member(arguments, "title"));
    result.start = stringValue(member(arguments, "start")); result.end = stringValue(member(arguments, "end"));
    result.zone = optionalString(arguments, "zone", zone); result.location = optionalString(arguments, "location");
    result.notes = optionalString(arguments, "notes"); result.allDay = optionalBool(arguments, "allDay", false);
    result.task = optionalBool(arguments, "task", false); result.busy = optionalBool(arguments, "busy", true);
    if (const auto* names = std::get_if<Array>(&member(arguments, "tags").storage())) {
        result.tags.emplace();
        for (const auto& name : *names) result.tags->push_back(stringValue(name));
    }
    auto unsignedField = [&](const char* key, std::optional<unsigned>& target) {
        if (member(arguments, key).kind() == ii::json::ValueKind::null) return;
        const int number = optionalInt(arguments, key, 0);
        if (number < 0) throw std::invalid_argument(std::string(key) + " must not be negative");
        target = static_cast<unsigned>(number);
    };
    unsignedField("priority", result.priority); unsignedField("progress", result.progress);
    unsignedField("repeatInterval", result.repeatInterval); unsignedField("repeatCount", result.repeatCount);
    if (const auto* repeat = std::get_if<std::string>(&member(arguments, "repeat").storage())) {
        const auto found = std::ranges::find(repeatNames, *repeat);
        if (found == repeatNames.end()) throw std::invalid_argument("Unknown recurrence frequency");
        result.repeat = static_cast<iiCalendarIntegration::Frequency>(found - repeatNames.begin());
    }
    const auto& alert = member(arguments, "alertMinutes").storage();
    if (const auto* minutes = std::get_if<std::int64_t>(&alert)) {
        if (*minutes < -1 || *minutes > 1440) throw std::invalid_argument("Invalid alert lead time");
        result.alertMinutes = static_cast<int>(*minutes);
    } else if (const auto* unsignedMinutes = std::get_if<std::uint64_t>(&alert)) {
        if (*unsignedMinutes > 1440) throw std::invalid_argument("Invalid alert lead time");
        result.alertMinutes = static_cast<int>(*unsignedMinutes);
    }
    if (const auto* url = std::get_if<std::string>(&member(arguments, "url").storage())) result.url = *url;
    if (const auto* deadline = std::get_if<std::string>(&member(arguments, "deadline").storage())) result.deadline = *deadline;
    const auto* linkedName = std::get_if<std::string>(&member(arguments, "linkedWorkName").storage());
    const auto* linkedUrl = std::get_if<std::string>(&member(arguments, "linkedWorkUrl").storage());
    if (linkedName && linkedUrl) result.linkedWork.emplace(*linkedName, *linkedUrl);
    else if (linkedName || linkedUrl) throw std::invalid_argument("Supply both the linked work name and URL");
    return result;
}
}

CalendarAgent::CalendarAgent(InternetAccountsReader internetAccounts, CalendarAgentWorkspaceFactory persistentWorkspace)
    : internetAccounts_(std::move(internetAccounts)), persistentWorkspace_(std::move(persistentWorkspace)) {}
CalendarAgent::~CalendarAgent() = default;

std::optional<std::string> CalendarAgent::handle(std::string_view line) {
    if (line.size() > 256 * 1024) return encode(error(Value(), -32700, "Message exceeds 256 KiB"));
    ii::json::Limits limits; limits.input_bytes = 256 * 1024;
    const auto message = ii::json::parse(line, limits);
    if (!message) return encode(error(Value(), -32700, "Invalid JSON"));
    const auto* fields = std::get_if<Object>(&message->storage());
    const auto* version = std::get_if<std::string>(&member(*message, "jsonrpc").storage());
    if (!fields || !version || *version != "2.0" || !std::holds_alternative<std::string>(member(*message, "method").storage()))
        return encode(error(Value(), -32600, "Invalid request"));
    const auto idIt = fields->find("id");
    const bool hasId = idIt != fields->end();
    Value id = hasId ? idIt->second : Value();
    if (hasId && !(std::holds_alternative<std::string>(id.storage()) || std::holds_alternative<std::int64_t>(id.storage()) ||
                   std::holds_alternative<std::uint64_t>(id.storage())))
        return encode(error(Value(), -32600, "Invalid request id"));
    const auto method = stringValue(member(*message, "method"));
    if (!hasId) {
        if (method == "notifications/initialized" && initialized_) ready_ = true;
        return std::nullopt;
    }
    if (method == "initialize") {
        if (initialized_) return encode(error(std::move(id), -32600, "Already initialized"));
        initialized_ = true;
        return encode(response(std::move(id), object({{"protocolVersion", Value("2025-11-25")},
            {"capabilities", object({{"tools", object({{"listChanged", Value(false)}})}})},
            {"serverInfo", object({{"name", Value("DaymarkAgent")}, {"version", Value("1.0")}})}})));
    }
    if (!ready_) return encode(error(std::move(id), -32002, "Server not initialized"));
    if (method == "ping") return encode(response(std::move(id), object({})));
    if (method == "tools/list") return encode(response(std::move(id), toolList()));
    if (method != "tools/call") return encode(error(std::move(id), -32601, "Method not found"));
    const auto& params = member(*message, "params");
    const auto& nameValue = member(params, "name");
    if (!std::holds_alternative<std::string>(nameValue.storage())) return encode(error(std::move(id), -32602, "Tool name is required"));
    const auto name = stringValue(nameValue);
    const auto definition = std::find_if(definitions().begin(), definitions().end(), [&](const auto& item) { return name == item.name; });
    if (definition == definitions().end()) return encode(response(std::move(id), toolFailure("Unknown tool")));
    Value emptyArguments = object({});
    const auto& given = member(params, "arguments");
    const auto* paramFields = std::get_if<Object>(&params.storage());
    const auto& arguments = paramFields && paramFields->contains("arguments") ? given : emptyArguments;
    try {
        validateArguments(*definition, arguments);
        Value result;
        if (name == "system.internet_accounts.list") {
            if (!internetAccounts_) throw std::runtime_error("Internet Accounts access is unavailable in this agent.");
            const auto snapshot = internetAccounts_();
            Array accounts;
            accounts.reserve(snapshot.accounts.size());
            auto optionalText = [](const std::optional<std::string>& value) { return value ? Value(*value) : Value(); };
            for (const auto& account : snapshot.accounts) {
                // Even a faulty injected provider cannot disclose protected
                // properties for a type whose access was not granted.
                accounts.push_back(object({{"identifier", optionalText(account.identifier)},
                    {"typeIdentifier", optionalText(account.typeIdentifier)}, {"accessGranted", Value(account.accessGranted)},
                    {"displayName", account.accessGranted ? optionalText(account.displayName) : Value()},
                    {"username", account.accessGranted ? optionalText(account.username) : Value()}}));
            }
            result = object({{"scope", Value("os_visible")}, {"complete", Value(false)},
                {"limitation", Value("The OS account database may omit accounts or include records outside Internet Accounts; completeness and settings correspondence cannot be verified.")},
                {"accounts", array(std::move(accounts))}});
        } else if (name == "calendar.open_daymark") {
            if (workspace_) throw std::invalid_argument("Close the current local session first");
            if (!persistentWorkspace_) throw std::runtime_error("The Daymark workspace is unavailable");
            auto workspace = persistentWorkspace_();
            if (!workspace) throw std::runtime_error("The Daymark workspace is unavailable");
            const auto zone = optionalString(arguments, "timeZone", iiCalendarIntegration::TimeZone::system().id());
            const iiCalendarIntegration::TimeZone timeZone(zone);
            const auto todayText = optionalString(arguments, "today");
            const auto now = todayText.empty() ? iiCalendarIntegration::Clock::sample().wallTime :
                timeZone.dayRange(iiCalendarIntegration::Date::parse(todayText)).start + iiCalendarIntegration::Duration(12 * 3600);
            const auto today = todayText.empty() ? timeZone.at(now).local.date : iiCalendarIntegration::Date::parse(todayText);
            auto presentation = std::make_unique<CalendarPresentation>(today, zone);
            owner_ = workspace->owner(); zone_ = zone; referenceNow_ = now.toString();
            workspace_ = std::move(workspace); presentation_ = std::move(presentation);
            result = object({{"owner", Value(owner_)}, {"scope", Value("daymark")}, {"timeZone", Value(zone_)}});
        } else if (name == "calendar.open_local") {
            if (workspace_) throw std::invalid_argument("Close the current local session first");
            const auto owner = stringValue(member(arguments, "owner"));
            const auto zone = optionalString(arguments, "timeZone", iiCalendarIntegration::TimeZone::system().id());
            const iiCalendarIntegration::TimeZone timeZone(zone);
            const auto todayText = optionalString(arguments, "today");
            const auto now = todayText.empty() ? iiCalendarIntegration::Clock::sample().wallTime :
                timeZone.dayRange(iiCalendarIntegration::Date::parse(todayText)).start + iiCalendarIntegration::Duration(12 * 3600);
            const auto today = todayText.empty() ? timeZone.at(now).local.date : iiCalendarIntegration::Date::parse(todayText);
            auto workspace = std::make_unique<CalendarWorkspace>(owner);
            auto presentation = std::make_unique<CalendarPresentation>(today, zone);
            owner_ = workspace->owner(); zone_ = zone; referenceNow_ = now.toString(); workspace_ = std::move(workspace); presentation_ = std::move(presentation);
            result = object({{"owner", Value(owner_)}, {"verified", Value(false)}, {"timeZone", Value(zone_)}});
        } else {
            if (!workspace_) throw std::invalid_argument("Open a local session first");
            // Another process may have committed since the previous request.
            // The workspace rejects inconsistent snapshots rather than
            // publishing a partial view or overwriting a newer revision.
            (void)workspace_->refreshFromDisk();
            if (name == "calendar.close_local") {
                presentation_.reset(); workspace_.reset(); owner_.clear(); zone_.clear(); referenceNow_.clear();
                result = object({{"closed", Value(true)}});
            } else if (name == "preferences.view.get") {
                result = viewPreferencesValue(workspace_->viewPreferences());
            } else if (name == "preferences.view.set") {
                const auto next = updatedViewPreferences(arguments, workspace_->viewPreferences());
                // Workspace validation also checks the IANA identifier before
                // either projection setting is changed.
                workspace_->setViewPreferences(next);
                presentation_->setViewPreferences(next);
                presentation_->setDisplayTimeZone(next.overrideDisplayTimeZone ? next.displayTimeZone : "",
                                                  iiCalendarIntegration::Instant::parse(referenceNow_));
                result = viewPreferencesValue(workspace_->viewPreferences());
            } else if (name.starts_with("calendar_set.")) {
                auto state = workspace_->calendarSets();
                const auto previous = state;
                if (name == "calendar_set.list") result = calendarSetStateValue(state);
                else {
                    if (name == "calendar_set.create") {
                        auto title = stringValue(member(arguments, "name"));
                        const auto first = title.find_first_not_of(" \t"), last = title.find_last_not_of(" \t");
                        title = first == std::string::npos ? std::string() : title.substr(first, last-first+1);
                        unsigned id = 1;
                        while (std::ranges::any_of(state.sets, [&](const auto& item) { return item.id == "set-" + std::to_string(id); })) ++id;
                        state.sets.push_back({"set-" + std::to_string(id), title});
                        result = calendarSetValue(state.sets.back());
                    } else if (name == "calendar_set.activate") {
                        state.activeId = stringValue(member(arguments, "setId"));
                    } else if (name == "calendar_set.evaluate_time") {
                        const auto preferences = workspace_->viewPreferences();
                        const auto zone = preferences.overrideDisplayTimeZone ? preferences.displayTimeZone : zone_;
                        state = advanceCalendarSetTime(std::move(state), iiCalendarIntegration::Instant::parse(stringValue(member(arguments, "instant"))),
                                                       iiCalendarIntegration::TimeZone(zone));
                    } else {
                        const auto id = stringValue(member(arguments, "setId"));
                        const auto set = std::ranges::find_if(state.sets, [&](const auto& item) { return item.id == id; });
                        if (set == state.sets.end()) throw std::invalid_argument("Calendar set is unavailable");
                        if (name == "calendar_set.remove") {
                            state.sets.erase(set); if (state.activeId == id) state.activeId.clear();
                            if (state.automaticRestoreId == id) state.automaticRestoreId.clear();
                        } else if (name == "calendar_set.defaults") {
                            set->defaultCalendarId = optionalString(arguments, "calendarId", set->defaultCalendarId);
                            set->defaultTaskListId = optionalString(arguments, "taskListId", set->defaultTaskListId);
                            set->defaultTaskAccountId.clear(); result = calendarSetValue(*set);
                        } else if (name == "calendar_set.time_rule") {
                            set->timeRule.enabled = optionalBool(arguments, "enabled", set->timeRule.enabled);
                            set->timeRule.weekdays = optionalInt(arguments, "weekdays", set->timeRule.weekdays);
                            set->timeRule.startMinute = optionalInt(arguments, "startMinute", set->timeRule.startMinute);
                            set->timeRule.endMinute = optionalInt(arguments, "endMinute", set->timeRule.endMinute);
                            result = calendarSetValue(*set);
                        } else {
                            const auto calendarId = stringValue(member(arguments, "calendarId"));
                            const auto calendars = workspace_->calendars();
                            const auto calendar = std::ranges::find_if(calendars, [&](const auto& item) { return item.id == calendarId && item.accountId.empty(); });
                            if (calendar == calendars.end()) throw std::invalid_argument("Local calendar is unavailable");
                            const bool included = optionalBool(arguments, "included", false);
                            if (name == "calendar_set.calendar") {
                                const auto item = std::ranges::find(set->calendarIds, calendarId);
                                if (included && item == set->calendarIds.end()) set->calendarIds.push_back(calendarId);
                                else if (!included && item != set->calendarIds.end()) set->calendarIds.erase(item);
                                if (!included && set->defaultCalendarId == calendarId) set->defaultCalendarId.clear();
                            } else if (name == "calendar_set.task_list") {
                                const auto item = std::ranges::find_if(set->taskLists, [&](const auto& list) { return list.accountId.empty() && list.listId == calendarId; });
                                if (included && item == set->taskLists.end()) set->taskLists.push_back({"", calendarId, calendar->name});
                                else if (!included && item != set->taskLists.end()) set->taskLists.erase(item);
                                if (!included && set->defaultTaskAccountId.empty() && set->defaultTaskListId == calendarId) set->defaultTaskListId.clear();
                            } else throw std::invalid_argument("Unknown calendar set operation");
                            result = calendarSetValue(*set);
                        }
                    }
                    if (name != "calendar_set.evaluate_time") preserveManualCalendarSetChoice(previous, state);
                    workspace_->setCalendarSets(state);
                    const auto active = std::ranges::find_if(state.sets, [&](const auto& item) { return item.id == state.activeId; });
                    presentation_->setCalendarSet(state.activeId.empty() || active == state.sets.end() ? std::nullopt : std::optional(*active));
                    if (name == "calendar_set.activate" || name == "calendar_set.remove" || name == "calendar_set.evaluate_time") result = calendarSetStateValue(state);
                }
            } else if (name == "calendar.create") {
                const auto color = calendarColorIndex(optionalString(arguments, "color", "automatic"));
                const auto calendar = workspace_->createCalendar(stringValue(member(arguments, "name")), color);
                const auto label = color == automaticCalendarColor ? std::string("automatic") : std::string(calendarColorOptions.at(static_cast<std::size_t>(color)).id);
                result = object({{"id", Value(calendar.id)}, {"name", Value(calendar.name)}, {"color", Value(label)}});
            } else if (name == "calendar.list") {
                Array calendars;
                for (const auto& calendar : workspace_->calendars()) {
                    const auto color = calendar.color == automaticCalendarColor ? std::string("automatic") : std::string(calendarColorOptions.at(static_cast<std::size_t>(calendar.color)).id);
                    calendars.push_back(object({{"id", Value(calendar.id)}, {"name", Value(calendar.name)}, {"color", Value(color)}}));
                }
                result = object({{"calendars", array(std::move(calendars))}});
            } else if (name == "calendar.backup") {
                const auto value = stringValue(member(arguments, "path"));
                const auto bytes = std::u8string(reinterpret_cast<const char8_t*>(value.data()), value.size());
                workspace_->backupTo(std::filesystem::path(bytes));
                result = object({{"saved", Value(true)}});
            } else if (name == "calendar.ics.preview" || name == "calendar.ics.import" || name == "calendar.ics.export") {
                const auto value = stringValue(member(arguments, "path"));
                const auto bytes = std::u8string(reinterpret_cast<const char8_t*>(value.data()), value.size());
                const auto path = std::filesystem::path(bytes);
                if (name == "calendar.ics.export") {
                    const auto target = stringValue(member(arguments, "calendarId"));
                    const auto calendars = workspace_->calendars();
                    if (std::ranges::none_of(calendars,[&](const auto& calendar){return calendar.id==target && calendar.accountId.empty();}))
                        throw std::invalid_argument("Choose a Daymark calendar to export");
                    const auto events = workspace_->events(target);
                    const auto now=iiCalendarIntegration::Clock::sample().wallTime;
                    const auto prepared=prepareCalendarIcsUids(events,std::to_string(now.seconds())+"-"+std::to_string(now.fraction()));
                    const auto contents=writeCalendarIcs(prepared,now);
                    workspace_->commitIcsUids(events,prepared);
                    writeCalendarIcsFile(path,contents);
                    result = object({{"exported",Value(static_cast<std::int64_t>(events.size()))}});
                } else {
                    const auto zone = optionalString(arguments,"timeZone",zone_);
                    auto events = parseCalendarIcs(readCalendarIcsFile(path),zone);
                    const auto count = events.size();
                    if (name == "calendar.ics.import") {
                        const auto target = stringValue(member(arguments,"calendarId"));
                        (void)workspace_->importEvents(target,std::move(events));
                    }
                    result = object({{name == "calendar.ics.preview" ? "items" : "imported",Value(static_cast<std::int64_t>(count))}});
                }
            } else if (name == "event.create" || name == "event.update") {
                const auto draft = draftFrom(arguments, zone_);
                iiCalendarIntegration::Event saved;
                if (name == "event.create") saved = workspace_->createEvent(draft);
                else {
                    const auto id = stringValue(member(arguments, "id"));
                    const bool specifiedOccurrence = member(arguments, "occurrenceStart").kind() != ii::json::ValueKind::null;
                    const auto occurrence = optionalString(arguments, "occurrenceStart");
                    if (specifiedOccurrence && occurrence.empty()) throw std::invalid_argument("An occurrence start must not be empty");
                    if (!specifiedOccurrence) saved = workspace_->updateEvent(id, draft);
                    else {
                        for (const char* field : {"location", "notes", "busy", "task", "priority", "progress", "deadline", "tags", "url", "repeat", "repeatInterval", "repeatCount", "alertMinutes", "linkedWorkName", "linkedWorkUrl"})
                            if (!std::holds_alternative<std::monostate>(member(arguments, field).storage()))
                                throw std::invalid_argument("An occurrence update supports only title and schedule fields");
                        saved = workspace_->updateLocalOccurrence(id, iiCalendarIntegration::Instant::parse(occurrence), draft);
                    }
                }
                result = eventValue(saved);
            } else if (name == "event.delete") {
                const auto id = stringValue(member(arguments, "id"));
                const auto event = workspace_->event(id);
                if (!event) throw std::invalid_argument("Item is no longer available");
                const bool specified = member(arguments, "occurrenceStart").kind() != ii::json::ValueKind::null;
                const auto value = optionalString(arguments, "occurrenceStart");
                const auto scope = optionalString(arguments, "scope");
                if (specified && value.empty()) throw std::invalid_argument("An occurrence start must not be empty");
                if (!scope.empty() && scope != "series") throw std::invalid_argument("Unknown deletion scope");
                if (scope == "series" && specified) throw std::invalid_argument("Series deletion cannot specify one occurrence");
                const auto occurrence = specified ? std::optional{iiCalendarIntegration::Instant::parse(value)} : std::nullopt;
                if (scope == "series") workspace_->deleteLocalSeries(id, event->revision);
                else workspace_->deleteLocalItem(id, occurrence, event->revision);
                result = object({{"id", Value(id)}, {"occurrenceStart", Value(value)}, {"scope", Value(scope)}, {"deleted", Value(true)}});
            } else if (name == "task.set_completed") {
                const auto id = stringValue(member(arguments, "id"));
                const bool specified = member(arguments, "occurrenceStart").kind() != ii::json::ValueKind::null;
                const auto value = optionalString(arguments, "occurrenceStart");
                if (specified && value.empty()) throw std::invalid_argument("An occurrence start must not be empty");
                const bool completed = optionalBool(arguments, "completed", false);
                if (specified) {
                    const auto task = workspace_->event(id);
                    if (!task) throw std::invalid_argument("Task is no longer available");
                    result = eventValue(workspace_->setTaskOccurrenceCompleted(id, iiCalendarIntegration::Instant::parse(value),
                        completed, iiCalendarIntegration::Clock::sample().wallTime, task->revision));
                } else result = eventValue(workspace_->setTaskCompleted(id, completed));
            } else if (name == "item.set_hidden") {
                const auto id = stringValue(member(arguments, "id"));
                const auto occurrence = optionalString(arguments, "occurrenceStart");
                const auto hidden = optionalBool(arguments, "hidden", false);
                workspace_->setEventHidden(id, occurrence, hidden);
                result = object({{"id", Value(id)}, {"occurrenceStart", Value(occurrence)}, {"hidden", Value(hidden)}});
            } else if (name == "event.set_badge") {
                const auto id = stringValue(member(arguments, "id"));
                const auto occurrence = optionalString(arguments, "occurrenceStart");
                const auto badge = stringValue(member(arguments, "badge"));
                workspace_->setEventBadge(id, occurrence, badge);
                result = object({{"id", Value(id)}, {"occurrenceStart", Value(occurrence)}, {"badge", Value(badge)}});
            } else if (name == "event.favorite_times") {
                using namespace iiCalendarIntegration;
                const auto eventId = stringValue(member(arguments, "id"));
                const auto event = workspace_->event(eventId);
                if (!event || event->kind != EventKind::Event || !event->range()) throw std::invalid_argument("A timed or all-day event is required");
                auto range = *event->range();
                const bool specified = member(arguments, "occurrenceStart").kind() != ii::json::ValueKind::null;
                const auto occurrence = optionalString(arguments, "occurrenceStart");
                if (specified && occurrence.empty()) throw std::invalid_argument("Occurrence start is required when specified");
                const auto start = specified ? Instant::parse(occurrence) : range.start;
                if (event->recurrence != RecurrenceRule{}) {
                    const auto occurrences = expand(*event, {start, start + Duration(0, 1)}, CalendarRegistry{});
                    const auto selected = std::ranges::find_if(occurrences, [&](const auto& item) { return item.range.start == start; });
                    if (selected == occurrences.end()) throw std::invalid_argument("The occurrence is not present in this series");
                    range = selected->range;
                } else if (start != range.start) throw std::invalid_argument("The occurrence does not match this event");
                const bool allDay = std::holds_alternative<AllDaySchedule>(event->schedule);
                Array times;
                if (!allDay) for (const auto& item : calendarFavoriteTimes(range, workspace_->viewPreferences().favoriteTimeZones))
                    times.push_back(object({{"timeZone", Value(item.id)}, {"start", Value(item.start)}, {"end", Value(item.end)}}));
                result = object({{"id", Value(eventId)}, {"occurrenceStart", Value(range.start.toString())}, {"allDay", Value(allDay)}, {"times", array(std::move(times))}});
            } else if (name == "event.list") {
                Array events;
                for (const auto& event : workspace_->events(stringValue(member(arguments, "calendarId")))) events.push_back(eventValue(event));
                result = object({{"events", array(std::move(events))}});
            } else if (name == "calendar.find_free_time") {
                const auto date = iiCalendarIntegration::Date::parse(stringValue(member(arguments, "date")));
                const iiCalendarIntegration::TimeZone zone(zone_);
                const auto first = date.addDays(-static_cast<int>(date.weekday() - 1));
                const auto cutoff = optionalString(arguments, "notBefore");
                const auto notBefore = cutoff.empty() ? zone.dayRange(first).start : iiCalendarIntegration::Instant::parse(cutoff);
                Array candidates;
                for (const auto& slot : calendarFindFreeSlots(workspace_->allEvents(), date, zone, notBefore))
                    candidates.push_back(object({{"date", Value(slot.date.toString())}, {"start", Value(slot.range.start.toString())},
                                                 {"end", Value(slot.range.end.toString())}}));
                result = object({{"scope", Value("local")}, {"minutes", Value(90)}, {"candidates", array(std::move(candidates))}});
            } else {
                const auto mode = optionalString(arguments, "mode");
                if (mode == "day") presentation_->setMode(CalendarMode::Day);
                else if (mode == "week") presentation_->setMode(CalendarMode::Week);
                else if (mode == "month") presentation_->setMode(CalendarMode::Month);
                else if (mode == "year") presentation_->setMode(CalendarMode::Year);
                else if (!mode.empty()) throw std::invalid_argument("Mode must be day, week, month or year");
                const auto date = optionalString(arguments, "date");
                if (!date.empty()) presentation_->selectDate(iiCalendarIntegration::Date::parse(date));
                const auto calendars = workspace_->calendars();
                std::vector<iiCalendarIntegration::Event> events;
                for (const auto& calendar : calendars) {
                    auto current = workspace_->events(calendar.id);
                    events.insert(events.end(), current.begin(), current.end());
                }
                presentation_->setHiddenItems(workspace_->hiddenItems());
                presentation_->setEventBadges(workspace_->eventBadges());
                const auto screen = presentation_->project(calendars, events);
                const auto preferences = workspace_->viewPreferences();
                const bool extra = preferences.showAdditionalTimeZone && (screen.mode == CalendarMode::Day || screen.mode == CalendarMode::Week);
                Array extraHours;
                if (extra) {
                    for (const auto& hour : calendarAdditionalHours(screen.anchor, iiCalendarIntegration::TimeZone(screen.zone),
                                                                     iiCalendarIntegration::TimeZone(preferences.additionalTimeZone)))
                        extraHours.push_back(object({{"hour", Value(hour.id)}, {"label", Value(hour.label)}}));
                }
                Array agenda;
                for (const auto& item : screen.agenda) agenda.push_back(displayValue(item));
                Array tasks;
                for (const auto& item : screen.tasksToday) tasks.push_back(displayValue(item));
                Array months;
                for (const auto& month : screen.yearMonths) months.push_back(monthValue(month));
                Array days;
                for (const auto& day : screen.timeline) {
                    Array allDay, lanes;
                    for (const auto& item : day.allDayEvents) allDay.push_back(displayValue(item));
                    for (const auto& lane : day.lanes) {
                        Array segments;
                        for (const auto& segment : lane.segments) {
                            if (segment.gap) continue;
                            segments.push_back(object({{"eventId", Value(segment.eventId)}, {"title", Value(segment.title)},
                                {"occurrenceStart", Value(segment.occurrenceStart)}, {"combined", Value(segment.combined)}, {"hidden", Value(segment.hidden)}, {"badge", Value(segment.badge)},
                                {"startMinute", Value(segment.startMinute)}, {"endMinute", Value(segment.endMinute)}}));
                        }
                        lanes.push_back(object({{"id", Value(lane.id)}, {"segments", array(std::move(segments))}}));
                    }
                    days.push_back(object({{"date", Value(day.id)}, {"today", Value(day.today)}, {"selected", Value(day.selected)}, {"weekend", Value(day.weekend)},
                        {"allDay", array(std::move(allDay))}, {"lanes", array(std::move(lanes))}}));
                }
                result = object({{"date", Value(screen.anchor.toString())}, {"heading", Value(screen.heading)},
                    {"mode", Value(modeName(screen.mode))}, {"timeZone", Value(screen.zone)}, {"agenda", array(std::move(agenda))},
                    {"additionalTimeZone", Value(extra ? preferences.additionalTimeZone : "")}, {"additionalTimeZoneHours", array(std::move(extraHours))},
                    {"tasksToday", array(std::move(tasks))}, {"timeline", array(std::move(days))},
                    {"month", monthValue(screen.month)}, {"yearMonths", array(std::move(months))}});
            }
        }
        return encode(response(std::move(id), toolResult(std::move(result))));
    } catch (const std::exception& failure) {
        return encode(response(std::move(id), toolFailure(failure.what())));
    }
}

void runCalendarAgent(std::istream& input, std::ostream& output, InternetAccountsReader internetAccounts,
                      CalendarAgentWorkspaceFactory persistentWorkspace) {
    CalendarAgent agent(std::move(internetAccounts), std::move(persistentWorkspace));
    constexpr std::size_t limit = 256 * 1024;
    std::string line;
    bool oversized = false;
    char character;
    while (input.get(character)) {
        if (character == '\n') {
            if (oversized) line.assign(limit + 1, ' ');
            if (auto response = agent.handle(line)) output << *response << '\n' << std::flush;
            line.clear(); oversized = false;
        } else if (line.size() < limit) {
            line.push_back(character);
        } else {
            oversized = true;
        }
    }
}
