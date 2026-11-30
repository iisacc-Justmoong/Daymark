#include "CalendarIcs.h"
#include <iiSDKCore>
#include <unicode/basictz.h>
#include <unicode/timezone.h>
#include <unicode/unistr.h>
#include <unicode/vtzone.h>
#include <algorithm>
#include <charconv>
#include <cctype>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <utility>

using namespace iiCalendarIntegration;
namespace {
constexpr std::size_t maxFile = 16 * 1024 * 1024, maxLine = 1024 * 1024, maxItems = 10000;
[[noreturn]] void bad(const std::string &message) { throw std::invalid_argument("ICS: " + message); }
std::string upper(std::string value) {
    for (auto &c : value)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return value;
}
struct Property final {
    std::string name, value;
    std::map<std::string, std::string, std::less<>> parameters;
};
struct Component final {
    std::string name, raw;
    std::vector<Property> properties;
    std::vector<Component> children;
};
std::vector<std::string> split(std::string_view value, char separator) {
    std::vector<std::string> result;
    for (;;) {
        const auto end = value.find(separator);
        result.emplace_back(value.substr(0, end));
        if (end == value.npos)
            break;
        value.remove_prefix(end + 1);
    }
    return result;
}
Property parseProperty(const std::string &line) {
    bool quoted = false;
    std::size_t colon = std::string::npos;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '"')
            quoted = !quoted;
        else if (line[i] == ':' && !quoted) {
            colon = i;
            break;
        }
    }
    if (colon == std::string::npos || quoted)
        bad("malformed property");
    const auto header = std::string_view(line).substr(0, colon);
    std::vector<std::string> parts;
    std::size_t start = 0;
    quoted = false;
    for (std::size_t i = 0; i <= header.size(); ++i) {
        if (i < header.size() && header[i] == '"')
            quoted = !quoted;
        if (i == header.size() || (header[i] == ';' && !quoted)) {
            parts.emplace_back(header.substr(start, i - start));
            start = i + 1;
        }
    }
    if (quoted || parts.empty() || parts[0].empty())
        bad("malformed property header");
    Property p{upper(parts[0]), line.substr(colon + 1), {}};
    for (std::size_t i = 1; i < parts.size(); ++i) {
        const auto equal = parts[i].find('=');
        if (equal == std::string::npos || equal == 0 || equal + 1 == parts[i].size())
            bad("malformed parameter");
        auto name = upper(parts[i].substr(0, equal));
        auto value = parts[i].substr(equal + 1);
        if (value.front() == '"') {
            if (value.size() < 2 || value.back() != '"')
                bad("malformed quoted parameter");
            value = value.substr(1, value.size() - 2);
        }
        if (value.find('^') != std::string::npos || !p.parameters.emplace(std::move(name), std::move(value)).second)
            bad("unsupported parameter encoding");
    }
    return p;
}
Component parseTree(std::string_view source) {
    if (source.empty() || source.size() > maxFile || source.find('\0') != source.npos)
        bad("invalid or oversized file");
    std::vector<std::string> lines;
    while (!source.empty()) {
        const auto end = source.find('\n');
        auto line = source.substr(0, end);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (line.find('\r') != line.npos || line.size() > maxLine)
            bad("invalid line");
        if (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
            if (lines.empty() || lines.back().size() + line.size() > maxLine)
                bad("invalid folded line");
            lines.back().append(line.substr(1));
        } else if (!line.empty()) {
            if (lines.size() >= 100000)
                bad("too many content lines");
            lines.emplace_back(line);
        }
        if (end == source.npos)
            break;
        source.remove_prefix(end + 1);
    }
    // RFC line folding may split a multibyte character. Validate UTF-8 only
    // after unfolding, so a valid value is not rejected at a byte boundary.
    for (const auto &line : lines)
        if (!ii::core::valid_utf8(line))
            bad("invalid UTF-8 content line");
    std::vector<Component> stack;
    std::optional<Component> root;
    for (const auto &line : lines) {
        const auto p = parseProperty(line);
        if (p.name == "BEGIN") {
            if (!p.parameters.empty() || stack.size() >= 4 || root)
                bad("invalid component nesting");
            for (auto &parent : stack)
                parent.raw += line + "\r\n";
            stack.push_back({upper(p.value), line + "\r\n", {}, {}});
            continue;
        }
        if (stack.empty())
            bad("content outside calendar");
        for (auto &parent : stack) {
            if (parent.raw.size() + line.size() > maxFile)
                bad("component too large");
            parent.raw += line + "\r\n";
        }
        if (p.name == "END") {
            if (!p.parameters.empty() || upper(p.value) != stack.back().name)
                bad("mismatched component");
            auto done = std::move(stack.back());
            stack.pop_back();
            if (stack.empty()) {
                if (root)
                    bad("multiple calendars");
                root = std::move(done);
            } else {
                if (stack.back().children.size() >= maxItems)
                    bad("too many components");
                stack.back().children.push_back(std::move(done));
            }
        } else {
            if (stack.back().properties.size() >= 10000)
                bad("too many properties");
            stack.back().properties.push_back(std::move(p));
        }
    }
    if (!stack.empty() || !root || root->name != "VCALENDAR")
        bad("incomplete calendar");
    return std::move(*root);
}
const Property *one(const Component &c, std::string_view name, bool required = false) {
    const Property *result = nullptr;
    for (const auto &p : c.properties)
        if (p.name == name) {
            if (result)
                bad("duplicate " + std::string(name));
            result = &p;
        }
    if (required && !result)
        bad("missing " + std::string(name));
    return result;
}
void parameters(const Property &p, std::initializer_list<std::string_view> allowed) {
    for (const auto &[name, value] : p.parameters) {
        (void)value;
        if (std::ranges::find(allowed, name) == allowed.end())
            bad("unsupported parameter on " + p.name + ": " + name);
    }
}
std::string param(const Property &p, std::string_view name) {
    auto it = p.parameters.find(name);
    return it == p.parameters.end() ? std::string{} : it->second;
}
std::string decoded(std::string_view value) {
    std::string result;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '\\') {
            result += value[i];
            continue;
        }
        if (++i == value.size())
            bad("unterminated text escape");
        if (value[i] == 'n' || value[i] == 'N')
            result += '\n';
        else if (value[i] == '\\' || value[i] == ',' || value[i] == ';')
            result += value[i];
        else
            bad("unsupported text escape");
    }
    return result;
}
std::vector<std::string> textList(std::string_view value) {
    std::vector<std::string> result;
    std::string item;
    bool escape = false;
    for (char c : value) {
        if (escape) {
            item += '\\';
            item += c;
            escape = false;
        } else if (c == '\\')
            escape = true;
        else if (c == ',') {
            result.push_back(decoded(item));
            item.clear();
        } else
            item += c;
    }
    if (escape)
        bad("unterminated text escape");
    result.push_back(decoded(item));
    return result;
}
std::string encoded(std::string_view value) {
    if (!ii::core::valid_utf8(value))
        bad("invalid text");
    std::string result;
    for (char c : value) {
        if (c == '\n') {
            result += "\\n";
            continue;
        }
        if (c == '\r' || c == '\0')
            bad("invalid text control");
        if (c == '\\' || c == ',' || c == ';')
            result += '\\';
        result += c;
    }
    return result;
}
unsigned number(std::string_view value, unsigned min, unsigned max, const char *label) {
    unsigned n = 0;
    auto parsed = std::from_chars(value.data(), value.data() + value.size(), n);
    if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || n < min || n > max)
        bad(std::string("invalid ") + label);
    return n;
}
int signedNumber(std::string_view value, int min, int max, const char *label) {
    int n = 0;
    auto parsed = std::from_chars(value.data(), value.data() + value.size(), n);
    if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || n < min || n > max ||
        n == 0)
        bad(std::string("invalid ") + label);
    return n;
}
std::string isoDate(std::string_view value) {
    if (value.size() != 8 || !std::ranges::all_of(value, [](unsigned char c) { return std::isdigit(c); }))
        bad("invalid date");
    return std::string(value.substr(0, 4)) + "-" + std::string(value.substr(4, 2)) + "-" +
           std::string(value.substr(6, 2));
}
Date dateValue(std::string_view value) {
    auto date = Date::parse(isoDate(value));
    if (date.year() < 1 || date.year() > 9999)
        bad("date outside ICS range");
    return date;
}
bool isDate(const Property &p) {
    return upper(param(p, "VALUE")) == "DATE" || (param(p, "VALUE").empty() && p.value.size() == 8);
}
struct ParsedTime final {
    Instant instant;
    std::string zone;
};
ParsedTime timeValue(const Property &p, const std::string &fallback) {
    parameters(p, {"TZID", "VALUE"});
    const auto type = upper(param(p, "VALUE"));
    if (!type.empty() && type != "DATE-TIME")
        bad("invalid date-time type");
    const std::string_view v(p.value);
    if ((v.size() != 15 && v.size() != 16) || v[8] != 'T')
        bad("invalid date-time");
    const auto date = dateValue(v.substr(0, 8));
    const auto clock = Time::parse(std::string(v.substr(9, 2)) + ":" + std::string(v.substr(11, 2)) + ":" +
                                   std::string(v.substr(13, 2)));
    auto zone = param(p, "TZID");
    if (v.size() == 16) {
        if (v.back() != 'Z' || !zone.empty())
            bad("invalid UTC date-time");
        return {Instant::parse(date.toString() + "T" + clock.toString() + "Z"), "UTC"};
    }
    if (zone.empty())
        zone = fallback;
    if (zone.empty())
        bad("floating time needs a time zone");
    return {TimeZone(zone).resolve({date, clock}, AmbiguousTime::Earlier, MissingTime::ShiftForward), zone};
}
std::int64_t duration(std::string_view value) {
    if (value.empty() || value.front() != 'P')
        bad("invalid duration");
    value.remove_prefix(1);
    bool time = false, any = false, week = false;
    int prior = -1;
    std::int64_t total = 0;
    while (!value.empty()) {
        if (value.front() == 'T' && !time && !week) {
            time = true;
            value.remove_prefix(1);
            continue;
        }
        std::size_t len = 0;
        while (len < value.size() && std::isdigit(static_cast<unsigned char>(value[len])))
            ++len;
        if (!len || len == value.size())
            bad("invalid duration");
        const auto n = number(value.substr(0, len), 0, 10000000, "duration");
        const char unit = value[len];
        value.remove_prefix(len + 1);
        const int rank = !time && unit == 'W'   ? 0
                         : !time && unit == 'D' ? 1
                         : time && unit == 'H'  ? 2
                         : time && unit == 'M'  ? 3
                         : time && unit == 'S'  ? 4
                                                : -1;
        if (rank < 0 || rank <= prior || week || (rank == 0 && (any || !value.empty())))
            bad("invalid duration");
        const std::int64_t scale = rank == 0 ? 604800 : rank == 1 ? 86400 : rank == 2 ? 3600 : rank == 3 ? 60 : 1;
        if (n > (std::numeric_limits<std::int64_t>::max() - total) / scale)
            bad("duration too large");
        total += n * scale;
        any = true;
        week = rank == 0;
        prior = rank;
    }
    if (!any || (time && prior < 2))
        bad("invalid duration");
    return total;
}
unsigned weekday(std::string_view value) {
    static constexpr std::string_view names[] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
    for (unsigned i = 0; i < 7; ++i)
        if (value == names[i])
            return i + 1;
    bad("invalid weekday");
}
std::string weekdayName(unsigned value) {
    static constexpr std::string_view names[] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
    if (value < 1 || value > 7)
        bad("invalid weekday");
    return std::string(names[value - 1]);
}
void parseRecurrence(Event &event, const Property &p, const std::string &zone) {
    parameters(p, {});
    std::set<std::string> seen;
    for (const auto &field : split(p.value, ';')) {
        const auto equal = field.find('=');
        if (equal == field.npos)
            bad("invalid recurrence rule");
        const auto key = upper(field.substr(0, equal)), value = upper(field.substr(equal + 1));
        if (!seen.insert(key).second || value.empty())
            bad("duplicate or empty recurrence field");
        if (key == "FREQ") {
            if (value == "DAILY")
                event.recurrence.frequency = Frequency::Daily;
            else if (value == "WEEKLY")
                event.recurrence.frequency = Frequency::Weekly;
            else if (value == "MONTHLY")
                event.recurrence.frequency = Frequency::Monthly;
            else if (value == "YEARLY")
                event.recurrence.frequency = Frequency::Yearly;
            else
                bad("unsupported recurrence frequency: " + value);
        } else if (key == "INTERVAL")
            event.recurrence.interval = number(value, 1, 100000, "repeat interval");
        else if (key == "COUNT")
            event.recurrence.count = number(value, 1, 100000, "repeat count");
        else if (key == "UNTIL") {
            Property until{"UNTIL", value, {}};
            const bool allDay = std::holds_alternative<AllDaySchedule>(event.schedule);
            if (value.size() == 8) {
                if (!allDay)
                    bad("timed recurrence UNTIL must be a UTC date-time");
                event.recurrence.until = TimeZone(zone).dayRange(dateValue(value)).start;
            } else {
                if (allDay || value.back() != 'Z')
                    bad("recurrence UNTIL does not match DTSTART");
                event.recurrence.until = timeValue(until, zone).instant;
            }
        } else if (key == "WKST")
            event.recurrence.weekStart = weekday(value);
        else if (key == "BYDAY") {
            for (const auto &part : split(value, ',')) {
                if (part.size() < 2)
                    bad("invalid recurrence weekday");
                const auto day = weekday(std::string_view(part).substr(part.size() - 2));
                auto prefix = std::string_view(part).substr(0, part.size() - 2);
                int ordinal = 0;
                if (!prefix.empty()) {
                    if (prefix.front() == '+')
                        prefix.remove_prefix(1);
                    ordinal = signedNumber(prefix, -5, 5, "weekday ordinal");
                }
                event.recurrence.weekdays.push_back({day, ordinal});
            }
        } else if (key == "BYMONTHDAY")
            for (const auto &item : split(value, ','))
                event.recurrence.monthDays.push_back(signedNumber(item, -31, 31, "month day"));
        else if (key == "BYMONTH")
            for (const auto &item : split(value, ','))
                event.recurrence.months.push_back(number(item, 1, 12, "month"));
        else
            bad("unsupported recurrence field: " + key);
    }
    if (event.recurrence.frequency == Frequency::None)
        bad("recurrence has no frequency");
    // The SDK projects these filters by calendar month. RFC yearly rules with
    // BYDAY/BYMONTHDAY and no BYMONTH instead expand across the entire year.
    if (event.recurrence.frequency == Frequency::Yearly && event.recurrence.months.empty() &&
        (!event.recurrence.weekdays.empty() || !event.recurrence.monthDays.empty()))
        bad("yearly weekday or month-day rules require an explicit BYMONTH");
    if (event.recurrence.frequency == Frequency::Weekly && !event.recurrence.monthDays.empty())
        bad("weekly recurrence cannot use BYMONTHDAY");
}
void appendRecurrenceDates(Event &event, const Property &p, const std::string &zone) {
    parameters(p, {"TZID", "VALUE"});
    auto &target = p.name == "EXDATE" ? event.recurrence.excluded : event.recurrence.additional;
    for (const auto &value : split(p.value, ',')) {
        Property entry = p;
        entry.value = value;
        if (isDate(entry)) {
            if (!std::holds_alternative<AllDaySchedule>(event.schedule) || !param(entry, "TZID").empty())
                bad("date recurrence does not match its schedule");
            target.push_back(TimeZone(zone).dayRange(dateValue(value)).start);
        } else {
            if (std::holds_alternative<AllDaySchedule>(event.schedule))
                bad("time recurrence does not match its schedule");
            target.push_back(timeValue(entry, zone).instant);
        }
        if (target.size() > maxItems)
            bad("too many recurrence dates");
    }
}
void validateZoneComponent(const Component &component) {
    const auto *tzid = one(component, "TZID", true);
    parameters(*tzid, {});
    if (tzid->value.empty())
        bad("missing time zone identifier");
    (void)TimeZone(tzid->value);
    UErrorCode error = U_ZERO_ERROR;
    const auto text = icu::UnicodeString::fromUTF8(component.raw);
    std::unique_ptr<icu::VTimeZone> fromFile(icu::VTimeZone::createVTimeZone(text, error));
    std::unique_ptr<icu::TimeZone> system(icu::TimeZone::createTimeZone(icu::UnicodeString::fromUTF8(tzid->value)));
    auto *basic = dynamic_cast<icu::BasicTimeZone *>(system.get());
    if (U_FAILURE(error) || !fromFile || !basic)
        bad("unsupported VTIMEZONE: " + tzid->value);
    // A named zone is used by the workspace recurrence engine. Validate every
    // representable ICS year, not just today's offset, before using that name.
    const auto equivalent =
        fromFile->hasEquivalentTransitions(*basic, -62135596800000.0, 253402300799000.0, false, error);
    if (U_FAILURE(error) || !equivalent)
        bad("custom time zone rules cannot be represented: " + tzid->value);
}
Alarm parseAlarm(const Component &c) {
    if (!c.children.empty())
        bad("nested alarm component");
    for (const auto &p : c.properties)
        if (p.name != "ACTION" && p.name != "TRIGGER" && p.name != "DESCRIPTION")
            bad("unsupported alarm property: " + p.name);
    const auto *action = one(c, "ACTION", true), *trigger = one(c, "TRIGGER", true);
    parameters(*action, {});
    parameters(*trigger, {});
    if (upper(action->value) != "DISPLAY" || trigger->value.empty() || trigger->value.front() != '-')
        bad("unsupported alarm action or trigger");
    Alarm alarm;
    alarm.action = "display";
    alarm.beforeStart = Duration(duration(std::string_view(trigger->value).substr(1)));
    if (const auto *desc = one(c, "DESCRIPTION")) {
        parameters(*desc, {});
        alarm.description = decoded(desc->value);
    }
    return alarm;
}
Event parseItem(const Component &c, const std::string &floatingZone) {
    static const std::set<std::string, std::less<>> allowed{"UID",
                                                            "DTSTAMP",
                                                            "DTSTART",
                                                            "DTEND",
                                                            "DUE",
                                                            "DURATION",
                                                            "SUMMARY",
                                                            "DESCRIPTION",
                                                            "LOCATION",
                                                            "URL",
                                                            "PRIORITY",
                                                            "PERCENT-COMPLETE",
                                                            "STATUS",
                                                            "TRANSP",
                                                            "CLASS",
                                                            "RRULE",
                                                            "EXDATE",
                                                            "RDATE",
                                                            "CATEGORIES",
                                                            "CREATED",
                                                            "LAST-MODIFIED",
                                                            "COMPLETED",
                                                            "SEQUENCE",
                                                            "ATTACH",
                                                            "X-DAYMARK-END",
                                                            "X-DAYMARK-ALLDAY-END",
                                                            "X-DAYMARK-ALLDAY-ZONE",
                                                            "X-DAYMARK-COMPLETED-EXACT",
                                                            "X-DAYMARK-CREATED-EXACT",
                                                            "X-DAYMARK-MODIFIED-EXACT",
                                                            "X-DAYMARK-PROGRESS-BEFORE",
                                                            "X-DAYMARK-LINKED-NAME"};
    for (const auto &p : c.properties)
        if (!allowed.contains(p.name))
            bad("unsupported " + c.name + " property: " + p.name);
    const auto *uid = one(c, "UID", true), *stamp = one(c, "DTSTAMP", true);
    parameters(*uid, {});
    parameters(*stamp, {});
    if (uid->value.empty() || uid->value.size() > 4096)
        bad("invalid UID");
    (void)timeValue(*stamp, "UTC");
    Event result;
    result.id = decoded(uid->value);
    result.calendarId = "ics-import";
    result.properties["ics.uid"] = result.id;
    result.kind = c.name == "VTODO" ? EventKind::Task : EventKind::Event;
    if (const auto *p = one(c, "SUMMARY")) {
        parameters(*p, {});
        result.title = decoded(p->value);
    }
    if (const auto *p = one(c, "DESCRIPTION")) {
        parameters(*p, {});
        result.description = decoded(p->value);
    }
    if (const auto *p = one(c, "LOCATION")) {
        parameters(*p, {});
        result.location.name = decoded(p->value);
    }
    if (const auto *p = one(c, "URL")) {
        parameters(*p, {"VALUE"});
        result.url = p->value;
    }
    if (const auto *p = one(c, "PRIORITY")) {
        parameters(*p, {});
        result.priority = number(p->value, 0, 9, "priority");
    }
    if (const auto *p = one(c, "PERCENT-COMPLETE")) {
        parameters(*p, {});
        if (result.kind != EventKind::Task)
            bad("progress on an event");
        result.percentComplete = number(p->value, 0, 100, "progress");
    }
    if (const auto *p = one(c, "STATUS")) {
        parameters(*p, {});
        const auto s = upper(p->value);
        if (s == "TENTATIVE")
            result.status = EventStatus::Tentative;
        else if (s == "CONFIRMED" || s == "NEEDS-ACTION")
            result.status = EventStatus::Confirmed;
        else if (s == "IN-PROCESS" && result.kind == EventKind::Task)
            result.status = EventStatus::InProgress;
        else if (s == "COMPLETED" && result.kind == EventKind::Task)
            result.status = EventStatus::Completed;
        else if (s == "CANCELLED")
            result.status = EventStatus::Cancelled;
        else
            bad("unsupported status");
    }
    if (const auto *p = one(c, "TRANSP")) {
        parameters(*p, {});
        const auto s = upper(p->value);
        if (s != "OPAQUE" && s != "TRANSPARENT")
            bad("invalid transparency");
        result.busy = s == "OPAQUE";
    }
    if (const auto *p = one(c, "CLASS")) {
        parameters(*p, {});
        const auto s = upper(p->value);
        if (s == "PUBLIC")
            result.visibility = Visibility::Public;
        else if (s == "PRIVATE")
            result.visibility = Visibility::Private;
        else if (s == "CONFIDENTIAL")
            result.visibility = Visibility::Confidential;
        else
            bad("invalid class");
    }
    if (const auto *p = one(c, "CATEGORIES")) {
        parameters(*p, {});
        result.tags = textList(p->value);
    }
    if (const auto *p = one(c, "CREATED")) {
        parameters(*p, {});
        result.created = timeValue(*p, "UTC").instant;
        result.updated = result.created;
    }
    if (const auto *p = one(c, "LAST-MODIFIED")) {
        parameters(*p, {});
        result.updated = timeValue(*p, "UTC").instant;
    }
    if (const auto *p = one(c, "COMPLETED")) {
        parameters(*p, {});
        if (result.kind != EventKind::Task)
            bad("completion on event");
        result.completed = timeValue(*p, "UTC").instant;
    }
    const auto precise = [&](std::string_view name, Instant &target) {
        if (const auto *p = one(c, name)) {
            parameters(*p, {});
            const auto exact = Instant::parse(p->value);
            if (exact.toString() != p->value || exact.seconds() != target.seconds())
                bad("precise timestamp conflicts with its standard value");
            target = exact;
        }
    };
    if (const auto *p = one(c, "X-DAYMARK-COMPLETED-EXACT")) {
        if (!result.completed)
            bad("precise completion has no standard timestamp");
        auto value = *result.completed;
        precise(p->name, value);
        result.completed = value;
    }
    if (one(c, "X-DAYMARK-CREATED-EXACT") && !one(c, "CREATED"))
        bad("precise creation has no standard timestamp");
    if (one(c, "X-DAYMARK-MODIFIED-EXACT") && !one(c, "LAST-MODIFIED"))
        bad("precise modification has no standard timestamp");
    precise("X-DAYMARK-CREATED-EXACT", result.created);
    precise("X-DAYMARK-MODIFIED-EXACT", result.updated);
    if (const auto *p = one(c, "X-DAYMARK-PROGRESS-BEFORE")) {
        parameters(*p, {});
        if (result.kind != EventKind::Task)
            bad("task progress metadata on event");
        result.properties["daymark.task.progressBeforeCompletion"] =
            std::to_string(number(p->value, 0, 99, "previous progress"));
    }
    const auto *attachment = one(c, "ATTACH"), *attachmentName = one(c, "X-DAYMARK-LINKED-NAME");
    if (attachment || attachmentName) {
        if (!attachment || !attachmentName)
            bad("attachment details cannot be preserved");
        parameters(*attachment, {"VALUE"});
        parameters(*attachmentName, {});
        if (!param(*attachment, "VALUE").empty() && upper(param(*attachment, "VALUE")) != "URI")
            bad("unsupported attachment value");
        if (attachment->value.empty())
            bad("attachment has no URL");
        result.attachments.push_back(
            {.id = "linked-work", .name = decoded(attachmentName->value), .uri = attachment->value});
    }
    if (const auto *p = one(c, "SEQUENCE")) {
        parameters(*p, {});
        result.properties["ics.sequence"] = std::to_string(number(p->value, 0, 1000000000, "sequence"));
    }
    const auto *start = one(c, "DTSTART"), *end = one(c, "DTEND"), *due = one(c, "DUE"), *dur = one(c, "DURATION");
    if (result.kind == EventKind::Event && !start)
        bad("event has no start");
    if (result.kind == EventKind::Event && due)
        bad("event has task due date");
    if (result.kind == EventKind::Task && end)
        bad("task has event end date");
    if ((end && dur) || (due && dur) || (!start && dur))
        bad("conflicting schedule properties");
    if (start) {
        parameters(*start, {"VALUE", "TZID"});
        if (isDate(*start)) {
            if (!param(*start, "TZID").empty())
                bad("all-day start has TZID");
            const auto first = dateValue(start->value);
            Date last = first.addDays(1);
            if (end) {
                parameters(*end, {"VALUE"});
                if (!isDate(*end))
                    bad("end type differs from start");
                last = dateValue(end->value);
            } else if (dur) {
                parameters(*dur, {});
                auto seconds = duration(dur->value);
                if (seconds % 86400)
                    bad("all-day duration is not whole days");
                last = first.addDays(seconds / 86400);
            }
            auto dayZone = floatingZone;
            if (const auto *p = one(c, "X-DAYMARK-ALLDAY-ZONE")) {
                parameters(*p, {});
                (void)TimeZone(p->value);
                dayZone = p->value;
            }
            result.schedule = AllDaySchedule{first, last, dayZone};
        } else {
            const auto first = timeValue(*start, floatingZone);
            auto last = first.instant;
            if (end) {
                if (isDate(*end))
                    bad("end type differs from start");
                last = timeValue(*end, floatingZone).instant;
            } else if (dur) {
                parameters(*dur, {});
                last = first.instant + Duration(duration(dur->value));
            }
            result.schedule = TimedSchedule{{first.instant, last}, first.zone};
        }
    }
    if (due) {
        if (isDate(*due))
            bad("date-only task deadlines are not representable");
        result.due = timeValue(*due, floatingZone).instant;
    }
    if (const auto *p = one(c, "X-DAYMARK-END")) {
        parameters(*p, {});
        auto *timed = std::get_if<TimedSchedule>(&result.schedule);
        if (result.kind != EventKind::Task || !due || !timed || dur)
            bad("independent task end has no matching deadline and start");
        const auto endInstant = Instant::parse(p->value);
        if (endInstant.toString() != p->value || endInstant < timed->range.start)
            bad("invalid independent task end");
        timed->range.end = endInstant;
    }
    if (const auto *p = one(c, "X-DAYMARK-ALLDAY-END")) {
        parameters(*p, {});
        auto *days = std::get_if<AllDaySchedule>(&result.schedule);
        if (result.kind != EventKind::Task || !due || !days || dur)
            bad("independent all-day end has no matching deadline and start");
        days->end = dateValue(p->value);
    }
    if (one(c, "X-DAYMARK-ALLDAY-ZONE") && !std::holds_alternative<AllDaySchedule>(result.schedule))
        bad("all-day zone on a timed item");
    if (const auto *p = one(c, "RRULE"))
        parseRecurrence(result, *p, result.zone());
    for (const auto &p : c.properties)
        if (p.name == "EXDATE" || p.name == "RDATE")
            appendRecurrenceDates(result, p, result.zone());
    for (const auto &child : c.children) {
        if (child.name != "VALARM")
            bad("unsupported item component: " + child.name);
        result.alarms.push_back(parseAlarm(child));
    }
    result.validate(CalendarRegistry{});
    return result;
}
std::string compactDate(Date date) {
    if (date.year() < 1 || date.year() > 9999)
        bad("date outside ICS range");
    auto text = date.toString();
    std::erase(text, '-');
    return text;
}
std::string compactUtc(Instant instant) {
    if (instant.fraction())
        bad("sub-second timestamps cannot be represented in ICS");
    auto text = instant.toString();
    if (text.size() != 20 || text.back() != 'Z')
        bad("instant outside ICS range");
    std::erase(text, '-');
    std::erase(text, ':');
    return text;
}
std::string compactLocal(Instant instant, const std::string &zone) {
    if (instant.fraction())
        bad("sub-second timestamps cannot be represented in ICS");
    const TimeZone tz(zone);
    const auto local = tz.at(instant).local;
    // A local RFC date-time denotes the earlier side of a repeated clock time.
    // Reject the later instant instead of silently exporting a different time.
    if (tz.resolve(local, AmbiguousTime::Earlier, MissingTime::ShiftForward) != instant)
        bad("ambiguous local time cannot be exported without changing its instant");
    auto clock = local.time.toString();
    std::erase(clock, ':');
    return compactDate(local.date) + "T" + clock;
}
void appendLine(std::string &out, std::string_view line) {
    if (line.find_first_of("\r\n") != line.npos || !ii::core::valid_utf8(line))
        bad("invalid output content line");
    bool first = true;
    while (!line.empty()) {
        const std::size_t available = first ? 75 : 74;
        auto n = std::min(available, line.size());
        while (n < line.size() && n > 0 && (static_cast<unsigned char>(line[n]) & 0xC0) == 0x80)
            --n;
        if (!n)
            bad("invalid UTF-8 line boundary");
        if (!first)
            out += ' ';
        out.append(line.substr(0, n));
        out += "\r\n";
        line.remove_prefix(n);
        first = false;
        if (out.size() > maxFile)
            bad("calendar is too large to export");
    }
    if (first)
        out += "\r\n";
}
std::string localParameter(const std::string &zone) {
    if (zone.empty() || zone.find_first_of("\";:,\r\n") != std::string::npos)
        bad("unsupported time zone identifier");
    (void)TimeZone(zone);
    return ";TZID=" + zone;
}
void appendTime(std::string &out, std::string_view name, Instant instant, const std::string &zone) {
    if (zone == "UTC")
        appendLine(out, std::string(name) + ":" + compactUtc(instant));
    else
        appendLine(out, std::string(name) + localParameter(zone) + ":" + compactLocal(instant, zone));
}
std::string formattedDuration(std::int64_t seconds) {
    if (seconds < 0)
        bad("negative duration");
    std::string text = "P";
    const auto days = seconds / 86400;
    seconds %= 86400;
    if (days)
        text += std::to_string(days) + "D";
    if (seconds || !days) {
        text += 'T';
        const auto hours = seconds / 3600;
        seconds %= 3600;
        const auto minutes = seconds / 60;
        seconds %= 60;
        if (hours)
            text += std::to_string(hours) + "H";
        if (minutes)
            text += std::to_string(minutes) + "M";
        if (seconds || (!hours && !minutes))
            text += std::to_string(seconds) + "S";
    }
    return text;
}
std::string rule(const Event &event) {
    const auto &r = event.recurrence;
    std::string text;
    switch (r.frequency) {
    case Frequency::None:
        return {};
    case Frequency::Daily:
        text = "FREQ=DAILY";
        break;
    case Frequency::Weekly:
        text = "FREQ=WEEKLY";
        break;
    case Frequency::Monthly:
        text = "FREQ=MONTHLY";
        break;
    case Frequency::Yearly:
        text = "FREQ=YEARLY";
        break;
    }
    if (r.interval != 1)
        text += ";INTERVAL=" + std::to_string(r.interval);
    if (r.count)
        text += ";COUNT=" + std::to_string(*r.count);
    if (r.until) {
        if (std::holds_alternative<AllDaySchedule>(event.schedule)) {
            const auto local = TimeZone(event.zone()).at(*r.until).local;
            if (local.time != Time())
                bad("all-day UNTIL is not local midnight");
            text += ";UNTIL=" + compactDate(local.date);
        } else
            text += ";UNTIL=" + compactUtc(*r.until);
    }
    if (r.weekStart != 1)
        text += ";WKST=" + weekdayName(r.weekStart);
    if (!r.weekdays.empty()) {
        text += ";BYDAY=";
        for (std::size_t i = 0; i < r.weekdays.size(); ++i) {
            if (i)
                text += ',';
            if (r.weekdays[i].ordinal)
                text += std::to_string(r.weekdays[i].ordinal);
            text += weekdayName(r.weekdays[i].weekday);
        }
    }
    if (!r.monthDays.empty()) {
        text += ";BYMONTHDAY=";
        for (std::size_t i = 0; i < r.monthDays.size(); ++i) {
            if (i)
                text += ',';
            text += std::to_string(r.monthDays[i]);
        }
    }
    if (!r.months.empty()) {
        text += ";BYMONTH=";
        for (std::size_t i = 0; i < r.months.size(); ++i) {
            if (i)
                text += ',';
            text += std::to_string(r.months[i]);
        }
    }
    return text;
}
void appendDates(std::string &out, std::string_view name, const Event &event, const std::vector<Instant> &values) {
    for (auto instant : values) {
        if (std::holds_alternative<AllDaySchedule>(event.schedule)) {
            const auto local = TimeZone(event.zone()).at(instant).local;
            if (local.time != Time())
                bad("all-day recurrence date is not midnight");
            appendLine(out, std::string(name) + ";VALUE=DATE:" + compactDate(local.date));
        } else
            appendTime(out, name, instant, event.zone());
    }
}
void validateExportable(const Event &event) {
    event.validate(CalendarRegistry{});
    if (event.kind != EventKind::Event && event.kind != EventKind::Task)
        bad("unsupported item kind");
    if (event.calendarSystem != "gregorian" || !event.color.empty() || !event.location.address.empty() ||
        !event.location.uri.empty() || event.location.latitude || event.location.longitude ||
        !event.participants.empty() || !event.links.empty())
        bad("item has details that ICS export cannot preserve");
    if (event.attachments.size() > 1 ||
        (!event.attachments.empty() && (event.attachments[0].id != "linked-work" || event.attachments[0].name.empty() ||
                                        event.attachments[0].uri.empty() || !event.attachments[0].mediaType.empty() ||
                                        event.attachments[0].byteSize)))
        bad("attachment details cannot be preserved");
    for (const auto &[key, value] : event.properties) {
        if (key == "daymark.task.progressBeforeCompletion") {
            if (event.kind != EventKind::Task)
                bad("task progress metadata on event");
            (void)number(value, 0, 99, "previous progress");
        } else if (key != "ics.uid" && key != "ics.sequence")
            bad("item has metadata that ICS export cannot preserve: " + key);
    }
    if (event.kind == EventKind::Event && (event.due || event.completed || event.percentComplete))
        bad("event has task-only data");
    for (const auto &alarm : event.alarms)
        if (alarm.action != "display" || alarm.beforeStart.fraction())
            bad("unsupported alarm");
}
void writeItem(std::string &out, const Event &event, Instant exportedAt) {
    validateExportable(event);
    const bool task = event.kind == EventKind::Task;
    appendLine(out, task ? "BEGIN:VTODO" : "BEGIN:VEVENT");
    const auto it = event.properties.find("ics.uid");
    const auto &uid = it == event.properties.end() ? event.id : it->second;
    if (uid.empty())
        bad("missing UID");
    appendLine(out, "UID:" + encoded(uid));
    appendLine(out, "DTSTAMP:" + compactUtc(exportedAt));
    if (const auto *timed = std::get_if<TimedSchedule>(&event.schedule)) {
        appendTime(out, "DTSTART", timed->range.start, timed->zone);
        if (!task)
            appendTime(out, "DTEND", timed->range.end, timed->zone);
        else if (timed->range.start != timed->range.end) {
            if (event.due)
                appendLine(out, "X-DAYMARK-END:" + timed->range.end.toString());
            else {
                const auto delta = timed->range.end - timed->range.start;
                if (delta.fraction())
                    bad("sub-second duration");
                appendLine(out, "DURATION:" + formattedDuration(delta.seconds()));
            }
        }
    } else if (const auto *day = std::get_if<AllDaySchedule>(&event.schedule)) {
        appendLine(out, "DTSTART;VALUE=DATE:" + compactDate(day->start));
        appendLine(out, "X-DAYMARK-ALLDAY-ZONE:" + day->zone);
        if (!task)
            appendLine(out, "DTEND;VALUE=DATE:" + compactDate(day->end));
        else if (day->start.addDays(1) != day->end) {
            if (event.due)
                appendLine(out, "X-DAYMARK-ALLDAY-END:" + compactDate(day->end));
            else
                appendLine(out, "DURATION:P" + std::to_string(day->end.epochDay() - day->start.epochDay()) + "D");
        }
    } else if (!task)
        bad("event has no schedule");
    if (event.due)
        appendLine(out, "DUE:" + compactUtc(*event.due));
    if (event.completed) {
        appendLine(out, "COMPLETED:" + compactUtc(Instant(event.completed->seconds())));
        if (event.completed->fraction())
            appendLine(out, "X-DAYMARK-COMPLETED-EXACT:" + event.completed->toString());
    }
    if (!event.title.empty())
        appendLine(out, "SUMMARY:" + encoded(event.title));
    if (!event.description.empty())
        appendLine(out, "DESCRIPTION:" + encoded(event.description));
    if (!event.location.name.empty())
        appendLine(out, "LOCATION:" + encoded(event.location.name));
    if (!event.url.empty())
        appendLine(out, "URL:" + event.url);
    if (event.priority)
        appendLine(out, "PRIORITY:" + std::to_string(event.priority));
    if (task)
        appendLine(out, "PERCENT-COMPLETE:" + std::to_string(event.percentComplete));
    switch (event.status) {
    case EventStatus::Tentative:
        if (task)
            bad("task tentative status unsupported");
        appendLine(out, "STATUS:TENTATIVE");
        break;
    case EventStatus::Confirmed:
        appendLine(out, task ? "STATUS:NEEDS-ACTION" : "STATUS:CONFIRMED");
        break;
    case EventStatus::InProgress:
        if (!task)
            bad("event progress status unsupported");
        appendLine(out, "STATUS:IN-PROCESS");
        break;
    case EventStatus::Completed:
        if (!task)
            bad("event completed status unsupported");
        appendLine(out, "STATUS:COMPLETED");
        break;
    case EventStatus::Cancelled:
        appendLine(out, "STATUS:CANCELLED");
        break;
    }
    appendLine(out, event.busy ? "TRANSP:OPAQUE" : "TRANSP:TRANSPARENT");
    appendLine(out, event.visibility == Visibility::Public    ? "CLASS:PUBLIC"
                    : event.visibility == Visibility::Private ? "CLASS:PRIVATE"
                                                              : "CLASS:CONFIDENTIAL");
    if (!event.tags.empty()) {
        std::string tags = "CATEGORIES:";
        for (std::size_t i = 0; i < event.tags.size(); ++i) {
            if (i)
                tags += ',';
            tags += encoded(event.tags[i]);
        }
        appendLine(out, tags);
    }
    if (event.created != Instant{}) {
        appendLine(out, "CREATED:" + compactUtc(Instant(event.created.seconds())));
        if (event.created.fraction())
            appendLine(out, "X-DAYMARK-CREATED-EXACT:" + event.created.toString());
    }
    if (event.updated != Instant{}) {
        appendLine(out, "LAST-MODIFIED:" + compactUtc(Instant(event.updated.seconds())));
        if (event.updated.fraction())
            appendLine(out, "X-DAYMARK-MODIFIED-EXACT:" + event.updated.toString());
    }
    if (const auto progress = event.properties.find("daymark.task.progressBeforeCompletion");
        progress != event.properties.end())
        appendLine(out, "X-DAYMARK-PROGRESS-BEFORE:" + progress->second);
    if (!event.attachments.empty()) {
        appendLine(out, "ATTACH;VALUE=URI:" + event.attachments[0].uri);
        appendLine(out, "X-DAYMARK-LINKED-NAME:" + encoded(event.attachments[0].name));
    }
    if (const auto seq = event.properties.find("ics.sequence"); seq != event.properties.end()) {
        (void)number(seq->second, 0, 1000000000, "sequence");
        appendLine(out, "SEQUENCE:" + seq->second);
    }
    if (const auto recurrence = rule(event); !recurrence.empty())
        appendLine(out, "RRULE:" + recurrence);
    appendDates(out, "EXDATE", event, event.recurrence.excluded);
    appendDates(out, "RDATE", event, event.recurrence.additional);
    for (const auto &alarm : event.alarms) {
        appendLine(out, "BEGIN:VALARM");
        appendLine(out, "ACTION:DISPLAY");
        appendLine(out, "TRIGGER:-" + formattedDuration(alarm.beforeStart.seconds()));
        appendLine(out, "DESCRIPTION:" + encoded(alarm.description));
        appendLine(out, "END:VALARM");
    }
    appendLine(out, task ? "END:VTODO" : "END:VEVENT");
}
} // namespace

std::vector<Event> parseCalendarIcs(std::string_view source, const std::string &floatingZone) {
    (void)TimeZone(floatingZone);
    const auto root = parseTree(source);
    for (const auto &p : root.properties) {
        if (p.name == "VERSION" || p.name == "PRODID" || p.name == "CALSCALE" || p.name == "X-WR-CALNAME" ||
            p.name == "X-WR-TIMEZONE")
            parameters(p, {});
        else
            bad("unsupported calendar property: " + p.name);
    }
    const auto *version = one(root, "VERSION", true);
    if (version->value != "2.0")
        bad("unsupported calendar version");
    (void)one(root, "PRODID", true);
    if (const auto *scale = one(root, "CALSCALE"); scale && upper(scale->value) != "GREGORIAN")
        bad("unsupported calendar scale");
    std::set<std::string> zones, ids;
    std::vector<Event> result;
    for (const auto &c : root.children)
        if (c.name == "VTIMEZONE") {
            const auto *id = one(c, "TZID", true);
            if (!zones.insert(id->value).second || zones.size() > 32)
                bad("duplicate or too many time zones");
            validateZoneComponent(c);
        }
    for (const auto &c : root.children) {
        if (c.name == "VTIMEZONE")
            continue;
        if (c.name != "VEVENT" && c.name != "VTODO")
            bad("unsupported calendar component: " + c.name);
        auto event = parseItem(c, floatingZone);
        if (!ids.insert(event.id).second)
            bad("duplicate UID or unsupported recurrence override");
        if (result.size() >= maxItems)
            bad("too many items");
        result.push_back(std::move(event));
    }
    return result;
}
std::string writeCalendarIcs(const std::vector<Event> &events, Instant exportedAt) {
    if (events.size() > maxItems)
        bad("too many items");
    std::set<std::string> zones, ids;
    for (const auto &event : events) {
        validateExportable(event);
        const auto it = event.properties.find("ics.uid");
        const auto &uid = it == event.properties.end() ? event.id : it->second;
        if (!ids.insert(uid).second)
            bad("duplicate UID");
        if (const auto *timed = std::get_if<TimedSchedule>(&event.schedule); timed && timed->zone != "UTC")
            zones.insert(timed->zone);
    }
    if (zones.size() > 32)
        bad("too many time zones");
    std::string result;
    appendLine(result, "BEGIN:VCALENDAR");
    appendLine(result, "VERSION:2.0");
    appendLine(result, "PRODID:-//iisacc//Daymark//EN");
    appendLine(result, "CALSCALE:GREGORIAN");
    for (const auto &zone : zones) {
        std::unique_ptr<icu::VTimeZone> tz(icu::VTimeZone::createVTimeZoneByID(icu::UnicodeString::fromUTF8(zone)));
        if (!tz)
            bad("cannot export time zone: " + zone);
        icu::UnicodeString data;
        UErrorCode error = U_ZERO_ERROR;
        tz->write(data, error);
        if (U_FAILURE(error))
            bad("cannot export time zone: " + zone);
        std::string utf8;
        data.toUTF8String(utf8);
        // ICU 78 writes its informational zone-version value without the
        // property name. Restore the standard extension prefix before exposing
        // the VTIMEZONE to any iCalendar consumer.
        const auto versionLine = "\r\n" + zone + "[";
        if (const auto position = utf8.find(versionLine); position != std::string::npos)
            utf8.insert(position + 2, "X-TZINFO:");
        if (utf8.empty() || utf8.size() + result.size() > maxFile)
            bad("time zone definition too large");
        result += utf8;
        if (!result.ends_with("\n"))
            result += "\r\n";
    }
    for (const auto &event : events)
        writeItem(result, event, Instant(exportedAt.seconds()));
    appendLine(result, "END:VCALENDAR");
    return result;
}

std::vector<Event> prepareCalendarIcsUids(std::vector<Event> events, std::string_view exportToken) {
    if (exportToken.empty() || exportToken.size() > 128 ||
        !std::ranges::all_of(exportToken, [](unsigned char c) { return std::isalnum(c) || c == '-'; }))
        bad("invalid export identity token");
    for (auto &event : events)
        if (!event.properties.contains("ics.uid")) {
            if (event.id.empty() || event.id.size() > 128 ||
                !std::ranges::all_of(event.id, [](unsigned char c) { return std::isalnum(c) || c == '-'; }))
                bad("item identity cannot be exported");
            event.properties["ics.uid"] = event.id + "-" + std::string(exportToken) + "@daymark.iisacc.com";
        }
    return events;
}

std::string readCalendarIcsFile(const std::filesystem::path &path) {
    if (path.empty() || !path.is_absolute() || path.filename().empty())
        bad("choose an absolute calendar file");
    std::error_code statusError;
    if (!std::filesystem::is_regular_file(path, statusError) || statusError)
        bad("calendar file is not a regular file");
    std::ifstream input(path, std::ios::binary);
    if (!input)
        bad("cannot open calendar file");
    std::string result;
    char buffer[8192];
    while (input) {
        input.read(buffer, sizeof(buffer));
        const auto count = input.gcount();
        if (count < 0 || static_cast<std::size_t>(count) > maxFile - result.size())
            bad("calendar file is too large");
        result.append(buffer, static_cast<std::size_t>(count));
    }
    if (!input.eof())
        bad("cannot read calendar file");
    return result;
}
void writeCalendarIcsFile(const std::filesystem::path &path, std::string_view bytes) {
    if (path.empty() || !path.is_absolute() || path.filename().empty())
        bad("choose an absolute calendar file");
    if (bytes.size() > maxFile)
        bad("calendar file is too large");
    std::filesystem::path directory;
    std::error_code error;
    for (unsigned i = 0; i < 100; ++i) {
        auto candidate = path.parent_path() / (".daymark-ics-" + std::to_string(i));
        if (std::filesystem::create_directory(candidate, error)) {
            directory = std::move(candidate);
            break;
        }
        error.clear();
    }
    if (directory.empty())
        bad("cannot prepare a private export file");
    struct Scratch final {
        std::filesystem::path directory;
        ~Scratch() {
            std::error_code e;
            std::filesystem::remove(directory / "calendar.ics", e);
            std::filesystem::remove(directory, e);
        }
    } scratch{directory};
#ifndef _WIN32
    std::filesystem::permissions(directory, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace,
                                 error);
    if (error)
        bad("cannot protect the export file");
#endif
    const auto temporary = directory / "calendar.ics";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output)
            bad("cannot create export file");
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.flush();
        if (!output)
            bad("cannot write export file");
        output.close();
        if (!output)
            bad("cannot finish export file");
    }
    std::filesystem::create_hard_link(temporary, path, error);
    if (error)
        bad("cannot create export; choose a new filename on a supported volume");
}
